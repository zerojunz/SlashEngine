#include "slash/command/history.hpp"

#include "history_diff.hpp"
#include "params.hpp"
#include "thumbnail.hpp"

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/history/log.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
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
    std::set<std::string, std::less<>> restores;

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
        if (!restores.empty()) {
            json::Array snapshots;
            for (const std::string& restored : restores) {
                snapshots.emplace_back(restored);
            }
            out["restores"] = std::move(snapshots);
        }
        return {std::move(out)};
    }
};

Summary summarize(const history::Change& change, const history::ShortIds& ids) {
    Summary summary;
    summary.change = &change;
    summary.id = change.id().empty() ? std::string() : ids.of(change.id());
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
        if (const json::Value* restores = line.find("restores");
            restores != nullptr && restores->is_array()) {
            for (const json::Value& restored : restores->as_array()) {
                if (restored.is_string()) {
                    summary.restores.insert(restored.as_string().substr(0, 8));
                }
            }
        }
    }
    return summary;
}

// One side of a file edit: the bytes, or why there are none.
struct FileSide {
    enum class State : std::uint8_t { Absent, Missing, Present };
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

// The first 8 hex digits of each snapshot ID an entry's restores names.
json::Array short_snapshot_ids(const json::Value& restores) {
    json::Array out;
    for (const json::Value& item : restores.as_array()) {
        if (item.is_string()) {
            out.emplace_back(item.as_string().substr(0, 8));
        }
    }
    return out;
}

Result<json::Value> entry_json(const history::Store& store, const history::Entry& entry,
                               const history::ShortIds& ids, bool values, bool full) {
    json::Object out;
    out["id"] = ids.of(entry.id);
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
    if (const json::Value* restores = line.find("restores");
        restores != nullptr && restores->is_array()) {
        out["restores"] = short_snapshot_ids(*restores);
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

// Where a history.log page of snapshots starts: the index after the one `before` names (a full ID,
// a unique prefix of 4 or more hex digits, or "start"), or the newest when it is empty.
struct SnapshotStart {
    bool ok = false;
    Reply failure;
    std::size_t index = 0;
};

SnapshotStart snapshot_page_start(const std::vector<history::SnapshotInfo>& snapshots,
                                  const history::ShortIds& ids, std::string_view before) {
    SnapshotStart result;
    std::string prefix(before);
    bool hex = prefix.size() >= 4;
    for (char& c : prefix) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isxdigit(byte) == 0) {
            hex = false;
            break;
        }
        c = static_cast<char>(std::tolower(byte));
    }
    std::vector<std::string_view> matches;
    if (before == "start") {
        matches = ids.starting_with(before);
        std::erase_if(matches, [](std::string_view id) { return id != "start"; });
    } else if (hex) {
        matches = ids.starting_with(prefix);
    }
    if (matches.empty()) {
        result.failure =
            param_error(code::kInvalidArgument, "/before",
                        "no snapshot has an id starting with \"" + std::string(before) +
                            "\"; use a snapshot ID from the "
                            "previous reply's next, at least 4 hex digits");
        return result;
    }
    if (matches.size() > 1) {
        std::string message = "\"" + std::string(before) + "\" matches " +
                              std::to_string(matches.size()) + " snapshots: ";
        for (std::size_t i = 0; i < matches.size() && i < 5; ++i) {
            if (i > 0) {
                message += ", ";
            }
            message += ids.of(matches[i]);
        }
        if (matches.size() > 5) {
            message += ", ...";
        }
        result.failure = param_error(code::kInvalidArgument, "/before", message);
        return result;
    }
    for (std::size_t i = 0; i < snapshots.size(); ++i) {
        if (snapshots[i].id == matches.front()) {
            result.ok = true;
            result.index = i + 1;
            return result;
        }
    }
    result.failure = param_error(code::kInvalidArgument, "/before", "no such snapshot");
    return result;
}

// history.log with snapshots: the snapshots and dropped worlds, newest first. limit, since and
// before page them; client, entity and path, which filter changes, don't apply.
Reply list_snapshot_infos(history::Recorder& recorder, const json::Value& params) {
    for (const char* filter : {"client", "entity", "path"}) {
        if (params.find(filter) != nullptr) {
            return param_error(code::kInvalidArgument, std::string("/") + filter,
                               std::string(filter) +
                                   " filters changes; it can't be used with snapshots");
        }
    }
    auto listed = history::list_snapshots(recorder.store());
    if (!listed) {
        return Reply::failure(listed.error());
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
    std::size_t limit = 20;
    if (const json::Value* given = params.find("limit"); given != nullptr && given->is_number()) {
        limit = static_cast<std::size_t>(given->as_int());
    }
    std::vector<std::string> all_ids;
    all_ids.reserve(listed.value().size());
    for (const history::SnapshotInfo& info : listed.value()) {
        all_ids.push_back(info.id);
    }
    const history::ShortIds ids(std::move(all_ids));
    std::size_t start = 0;
    if (const json::Value* before = params.find("before");
        before != nullptr && before->is_string()) {
        const SnapshotStart resolved =
            snapshot_page_start(listed.value(), ids, before->as_string());
        if (!resolved.ok) {
            return resolved.failure;
        }
        start = resolved.index;
    }
    json::Array items;
    std::string last_id;
    bool more = false;
    for (std::size_t i = start; i < listed.value().size(); ++i) {
        const history::SnapshotInfo& info = listed.value()[i];
        if (since_ms.has_value()) {
            const std::optional<std::int64_t> time =
                work::line_time(json::Object{{"time", info.time}});
            if (!time.has_value() || *time < *since_ms) {
                continue;
            }
        }
        if (items.size() == limit) {
            more = true;
            break;
        }
        json::Object item;
        last_id = ids.of(info.id);
        item["id"] = last_id;
        item["label"] = info.label;
        item["time"] = info.time;
        if (!info.client.empty()) {
            item["client"] = info.client;
        }
        item["files"] = static_cast<std::int64_t>(info.files);
        if (info.scene.has_value()) {
            item["scene"] = *info.scene;
            item["unsaved"] = info.unsaved;
        }
        item["frame"] = info.frame;
        if (info.dropped) {
            item["dropped"] = true;
        }
        if (info.checkpoint.is_object()) {
            json::Object checkpoint;
            checkpoint["session"] = json::string_at(info.checkpoint, "session");
            if (const json::Value* n = info.checkpoint.find("n"); n != nullptr) {
                checkpoint["n"] = *n;
            }
            item["checkpoint"] = std::move(checkpoint);
        }
        items.emplace_back(std::move(item));
    }
    json::Object result;
    result["snapshots"] = std::move(items);
    if (more) {
        result["more"] = true;
        result["next"] = last_id;
    }
    return Reply::success(json::Value(std::move(result)));
}

Reply history_log(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    if (const json::Value* snapshots = params.find("snapshots");
        snapshots != nullptr && snapshots->is_bool() && snapshots->as_bool()) {
        return list_snapshot_infos(*recorder, params);
    }
    auto changes = history::read_changes(recorder->store());
    if (!changes) {
        return Reply::failure(changes.error());
    }
    const std::vector<history::Change>& all = changes.value();
    const history::ShortIds ids(all_entry_ids(all));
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
    // Newest first: from the change before `before`, else from the newest.
    std::size_t start = all.size();
    if (const json::Value* before = params.find("before");
        before != nullptr && before->is_string()) {
        const IdResolution resolved = resolve_id(all, ids, before->as_string());
        if (!resolved.ok) {
            return resolved.failure;
        }
        start = static_cast<std::size_t>(resolved.change - all.data());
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
    // Only as many changes are summed up as the page needs, and one more to know there are more.
    json::Array changes_out;
    std::string last_id;
    bool more = false;
    for (std::size_t i = start; i-- > 0;) {
        const Summary summary = summarize(all[i], ids);
        if (!matches(summary)) {
            continue;
        }
        if (changes_out.size() == limit) {
            more = true;
            break;
        }
        changes_out.push_back(summary.to_json());
        last_id = summary.id;
    }
    json::Object result;
    result["changes"] = std::move(changes_out);
    if (more) {
        result["next"] = last_id;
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
    const history::ShortIds ids(all_entry_ids(all));
    const IdResolution resolved = resolve_id(all, ids, raw);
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
    const Summary summary = summarize(*resolved.change, ids);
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
    const history::Store& store = recorder->store();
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
    const history::ShortIds ids(all_entry_ids(all));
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
        const std::int64_t wanted = *number;
        for (const history::Change& change : all) {
            if (change.writer == recorder->writer() && change.number == wanted) {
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
    const std::string client = session.history_client();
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
    const history::ShortIds ids(all_entry_ids(all));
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

Reply history_snapshot(Session& session, const json::Value& params) {
    if (session.depth() > 1) {
        return Reply::failure(code::kInvalidArgument, "history.snapshot can't run inside a batch");
    }
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    if (recorder->paused()) {
        return Reply::failure(code::kInvalidArgument,
                              "snapshots wait until the game stops playing");
    }
    const json::Value* label = params.find("label");
    history::SnapshotInput input;
    input.label = label != nullptr && label->is_string() ? label->as_string() : std::string();
    input.client = session.history_client();
    bool with_frame = true;
    if (const json::Value* given = params.find("frame"); given != nullptr && given->is_bool()) {
        with_frame = given->as_bool();
    }
    // The world is kept when there is one to keep: a scene is open, or the world has edits. A bare
    // session's empty world would otherwise replace the one a later restore finds open.
    const bool keeps_world = !session.scene_path().empty() || session.unsaved();
    if (keeps_world) {
        input.world =
            history::SnapshotWorld{session.scene_path(), session.unsaved(), session.save().scene};
    }
    if (with_frame) {
        input.frame = draw_thumbnail(session);
    }
    auto taken = recorder->snapshot(input);
    if (!taken) {
        return Reply::failure(taken.error());
    }
    auto listed = history::list_snapshots(recorder->store());
    if (!listed) {
        return Reply::failure(listed.error());
    }
    std::vector<std::string> all_ids;
    for (const history::SnapshotInfo& info : listed.value()) {
        all_ids.push_back(info.id);
    }
    const history::ShortIds ids(std::move(all_ids));
    json::Object out;
    out["id"] = ids.of(taken.value().id);
    out["label"] = input.label;
    out["files"] = static_cast<std::int64_t>(taken.value().files);
    out["stored"] = static_cast<std::int64_t>(taken.value().stored);
    if (keeps_world) {
        out["scene"] = session.scene_path();
        out["unsaved"] = session.unsaved();
    }
    json::Value frame;
    if (input.frame.has_value()) {
        frame["width"] = static_cast<std::int64_t>(input.frame->width);
        frame["height"] = static_cast<std::int64_t>(input.frame->height);
    }
    out["frame"] = std::move(frame);
    return Reply::success(json::Value(std::move(out)));
}

constexpr std::string_view kEarlierUnsavedScene = "<an earlier unsaved world>";

bool is_foreign_unsaved_scene(std::string_view scene) {
    return scene.starts_with("<unsaved world of ") && scene.ends_with('>');
}

std::int64_t entry_number(const history::Entry& entry) {
    const json::Value* n = entry.line.find("n");
    return n != nullptr && n->is_int() ? n->as_int() : 0;
}

// The project as it is now for the revert planner: this session's open scene (or another
// session's unsaved world marker) and project files read through the session's staging.
history::RevertSource revert_now(Session& session) {
    history::RevertSource now;
    now.scene = [&session](const std::string& scene) -> Result<json::Value> {
        if (scene == session.scene_path()) {
            return json::Value(session.save().scene);
        }
        if (scene == kEarlierUnsavedScene) {
            return make_error(ErrorCode::InvalidArgument,
                              "an unsaved world this session has since replaced");
        }
        if (is_foreign_unsaved_scene(scene)) {
            return make_error(ErrorCode::InvalidArgument, "another session's unsaved world");
        }
        if (scene.empty()) {
            return make_error(ErrorCode::InvalidArgument,
                              "the unsaved world this entry edited is no longer open");
        }
        auto text = session.read_project_file(scene);
        if (!text) {
            return text.error();
        }
        if (!text.value().has_value()) {
            return make_error(ErrorCode::NotFound, "scene file " + scene + " does not exist");
        }
        auto parsed = json::parse(*text.value());
        if (!parsed) {
            return make_error(ErrorCode::InvalidArgument,
                              "scene file " + scene +
                                  " is not valid JSON: " + parsed.error().message);
        }
        return std::move(parsed).value();
    };
    now.file = [&session](const std::string& path) -> Result<std::optional<std::string>> {
        return session.read_project_file(path);
    };
    return now;
}

// Reads prefab files a scene or prefab names while formatting a reverted file.
world::FileReader project_reader(Session& session) {
    return [&session](std::string_view path) -> Result<std::string> {
        auto text = session.read_project_file(path);
        if (!text) {
            return text.error();
        }
        if (!text.value().has_value()) {
            return make_error(ErrorCode::NotFound,
                              "project file " + std::string(path) + " does not exist");
        }
        return *text.value();
    };
}

Result<json::Value> conflict_json(const history::Store& store,
                                  const history::RevertConflict& conflict,
                                  const history::ShortIds& ids) {
    json::Object out;
    out["entry"] = ids.of(conflict.entry);
    out["kind"] = conflict.kind;
    if (!conflict.scene.empty()) {
        out["scene"] = conflict.scene;
    }
    if (!conflict.id.empty()) {
        out["id"] = conflict.id;
    }
    if (!conflict.component.empty()) {
        out["component"] = conflict.component;
    }
    if (!conflict.pointer.empty()) {
        out["pointer"] = conflict.pointer;
    }
    if (!conflict.path.empty()) {
        out["path"] = conflict.path;
    }
    if (conflict.expected.has_value()) {
        auto resolved = resolve_object_refs(store, *conflict.expected);
        if (!resolved) {
            return resolved.error();
        }
        out["expected"] = std::move(resolved).value();
    }
    if (conflict.now.has_value()) {
        auto resolved = resolve_object_refs(store, *conflict.now);
        if (!resolved) {
            return resolved.error();
        }
        out["now"] = std::move(resolved).value();
    }
    if (!conflict.at.empty()) {
        out["at"] = conflict.at;
    }
    if (!conflict.later.empty()) {
        json::Array later;
        for (const history::LaterEntry& entry : conflict.later) {
            later.emplace_back(json::Object{
                {"id", ids.of(entry.id)}, {"client", entry.client}, {"label", entry.label}});
        }
        out["later"] = std::move(later);
    }
    return json::Value(std::move(out));
}

Result<json::Array> conflicts_json(const history::Store& store,
                                   const std::vector<history::RevertConflict>& conflicts,
                                   const history::ShortIds& ids) {
    json::Array out;
    for (const history::RevertConflict& conflict : conflicts) {
        auto item = conflict_json(store, conflict, ids);
        if (!item) {
            return item.error();
        }
        out.push_back(std::move(item).value());
    }
    return out;
}

Reply history_revert(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    // A batch that replaced the world acts on a world no entry or undo step records yet.
    if (session.world_replaced_in_call()) {
        return Reply::failure(code::kConflict,
                              "history.revert can't follow a command that replaced the world in "
                              "the same batch; run it on its own");
    }
    bool include_later = false;
    if (const json::Value* given = params.find("include_later");
        given != nullptr && given->is_bool()) {
        include_later = given->as_bool();
    }
    bool one_entry = false;
    if (const json::Value* given = params.find("entry"); given != nullptr && given->is_bool()) {
        one_entry = given->as_bool();
    }
    const json::Value* id_value = params.find("id");
    const std::string raw =
        id_value != nullptr && id_value->is_string() ? id_value->as_string() : std::string();
    auto read = history::read_changes(recorder->store());
    if (!read) {
        return Reply::failure(read.error());
    }
    const std::vector<history::Change>& all = read.value();
    const history::ShortIds ids(all_entry_ids(all));
    const IdResolution resolved = resolve_id(all, ids, raw, one_entry);
    if (!resolved.ok) {
        return resolved.failure;
    }
    std::vector<std::string> targets;
    targets.reserve(resolved.entries.size());
    for (const history::Entry* entry : resolved.entries) {
        targets.push_back(entry->id);
    }

    // Another session's unsaved world is not this session's "" world: name it so its edits
    // never block this session's, and reading it fails as another session's unsaved world. This
    // session's own lines from a world it has since replaced are named apart too.
    const history::Writer self = recorder->writer();
    const std::int64_t replaced_from = session.unsaved_world_from();
    std::vector<history::Change> changes = all;
    for (history::Change& change : changes) {
        for (history::Entry& entry : change.entries) {
            json::Value* world = entry.line.find("world");
            if (world == nullptr || !world->is_object() ||
                !json::string_at(*world, "scene").empty()) {
                continue;
            }
            if (entry.writer == self) {
                if (replaced_from > 0 && entry_number(entry) <= replaced_from) {
                    (*world)["scene"] = kEarlierUnsavedScene;
                }
                continue;
            }
            (*world)["scene"] = "<unsaved world of " + entry.writer.key() + ">";
        }
    }

    auto planned = history::plan_revert(recorder->store(), changes, targets, include_later,
                                        revert_now(session));
    if (!planned) {
        return Reply::failure(planned.error());
    }
    history::RevertPlan& plan = planned.value();
    const std::string& open_scene = session.scene_path();
    // Prefabs are read as the revert leaves them: one this revert puts back, changes or removes
    // comes from the plan, the rest from the project.
    const world::FileReader project = project_reader(session);
    const world::FileReader reader = [&plan,
                                      &project](std::string_view path) -> Result<std::string> {
        for (const history::FileEdit& edit : plan.files) {
            if (edit.path != path) {
                continue;
            }
            if (!edit.after.has_value()) {
                return make_error(ErrorCode::NotFound,
                                  "project file " + edit.path + " is removed by this revert");
            }
            return *edit.after;
        }
        return project(path);
    };
    // A closed scene this revert puts back both through world edits and through a restore's
    // write of its file is written once, from the file edit, when the two agree. When they don't
    // (older edits of the scene reverted along with the restore, or a restore over unsaved edits
    // since left), only the open scene can take both, the world and the file: a `scene` conflict.
    std::set<std::string, std::less<>> written_by_file;
    for (const history::FileEdit& edit : plan.files) {
        const auto by_world = plan.scenes.find(edit.path);
        if (edit.path == open_scene || by_world == plan.scenes.end()) {
            continue;
        }
        if (edit.after.has_value()) {
            auto from_world =
                world::format_scene(session.components(), json::write(by_world->second), reader);
            auto from_file = world::format_scene(session.components(), *edit.after, reader);
            if (!from_world || !from_file) {
                continue; // writing it reports the error
            }
            if (from_world.value() == from_file.value()) {
                written_by_file.insert(edit.path);
                continue;
            }
        }
        history::RevertConflict conflict;
        conflict.kind = "scene";
        conflict.scene = edit.path;
        conflict.path = edit.path;
        for (const std::string& id : plan.entries) {
            const auto writes_it = [&](const history::Entry& entry) {
                const json::Value* files = entry.line.find("files");
                return entry.id == id && entry.line.find("restores") != nullptr &&
                       files != nullptr && files->find(edit.path) != nullptr;
            };
            for (const history::Change& change : changes) {
                if (std::ranges::any_of(change.entries, writes_it)) {
                    conflict.entry = id;
                }
            }
            if (!conflict.entry.empty()) {
                break;
            }
        }
        plan.conflicts.push_back(std::move(conflict));
    }
    auto conflicts = conflicts_json(recorder->store(), plan.conflicts, ids);
    if (!conflicts) {
        return Reply::failure(conflicts.error());
    }

    const std::vector<history::OpenScene> open =
        history::open_scenes(recorder->options().project_root);
    // Another writer session with the scene open means the revert must not write it.
    const auto refuse_if_open_elsewhere = [&](const std::string& scene) -> std::optional<Reply> {
        for (const history::OpenScene& writer : open) {
            if (writer.scene == scene && writer.session != self.session) {
                json::Object data;
                data["scene"] = scene;
                data["session"] = writer.session;
                data["client"] = writer.client;
                return Reply::failure(code::kConflict,
                                      "\"" + scene + "\" is open in session " + writer.session +
                                          " (" + writer.client +
                                          "); close it there before reverting it",
                                      json::Value(std::move(data)));
            }
        }
        return std::nullopt;
    };
    for (const std::string& scene : plan.scenes_touched) {
        if (scene.empty() || scene == open_scene || scene == kEarlierUnsavedScene ||
            is_foreign_unsaved_scene(scene)) {
            continue;
        }
        if (std::optional<Reply> refused = refuse_if_open_elsewhere(scene)) {
            return *refused;
        }
    }
    bool mirrors_open_scene = false;
    // A restore's own edit of the open scene's file, next to its world edits: the world comes from
    // them, the file is written, and the world is saved when it matches the file.
    bool rewrites_open_scene = false;
    if (!open_scene.empty()) {
        for (const history::FileEdit& edit : plan.files) {
            if (edit.path != open_scene) {
                continue;
            }
            if (!edit.after.has_value()) {
                return Reply::failure(
                    code::kConflict,
                    "the scene this session has open reverts through its world edits; revert "
                    "the change that made them");
            }
            const bool with_world = plan.scenes.contains(open_scene);
            if (session.unsaved() && !with_world) {
                return Reply::failure(code::kConflict,
                                      "this session has unsaved edits to " + open_scene +
                                          ", which this revert rewrites; save or reopen it first");
            }
            // The batch's own edits and replacements aren't in `unsaved()` until it ends.
            if (session.world_edited_in_call() || session.world_replaced_in_call()) {
                return Reply::failure(code::kConflict,
                                      "an earlier command in this call changed the project; a "
                                      "revert that rewrites " +
                                          open_scene + " must run on its own");
            }
            if (std::optional<Reply> refused = refuse_if_open_elsewhere(open_scene)) {
                return *refused;
            }
            mirrors_open_scene = !with_world;
            rewrites_open_scene = with_world;
        }
    }
    for (const auto& [scene, value] : plan.scenes) {
        (void)value;
        if (scene == ".slash" || scene.starts_with(".slash/")) {
            return Reply::failure(code::kInvalidArgument,
                                  "a revert cannot change " + scene + " under .slash/");
        }
    }
    for (const history::FileEdit& edit : plan.files) {
        if (edit.path == ".slash" || edit.path.starts_with(".slash/")) {
            return Reply::failure(code::kInvalidArgument,
                                  "a revert cannot change " + edit.path + " under .slash/");
        }
    }

    const bool dry_run = session.dry_running();
    if (!plan.conflicts.empty() && !dry_run) {
        json::Object data;
        data["conflicts"] = std::move(conflicts).value();
        const std::size_t count = plan.conflicts.size();
        const bool has_later =
            std::ranges::any_of(plan.conflicts, [](const history::RevertConflict& conflict) {
                return !conflict.later.empty();
            });
        return Reply::failure(
            code::kConflict,
            std::to_string(count) +
                (count == 1 ? " edit can't be reverted; " : " edits can't be reverted; ") +
                "see conflicts" +
                (has_later ? ", or pass include_later to revert the later entries first" : ""),
            json::Value(std::move(data)));
    }

    // Format everything before staging anything, so a file that can't be read or formatted
    // changes nothing.
    struct PendingFile {
        std::string path;
        std::optional<std::string> before;
        std::optional<std::string> after;
    };
    const auto would_not_load = [&](const std::string& message) {
        json::Value data;
        data["scene"] = open_scene;
        return Reply::failure(code::kConflict, "the reverted world would not load: " + message,
                              std::move(data));
    };
    std::vector<PendingFile> writes;
    std::optional<json::Value> mirror_scene;
    std::optional<json::Value> rewritten_scene;
    for (const auto& [scene, value] : plan.scenes) {
        if (scene == open_scene || written_by_file.contains(scene)) {
            continue;
        }
        auto before = session.read_project_file(scene);
        if (!before) {
            return Reply::failure(before.error());
        }
        auto formatted = world::format_scene(session.components(), json::write(value), reader);
        if (!formatted) {
            return Reply::failure(formatted.error());
        }
        writes.push_back(
            PendingFile{scene, std::move(before).value(), std::move(formatted).value()});
    }
    for (const history::FileEdit& edit : plan.files) {
        if (!edit.after.has_value()) {
            writes.push_back(PendingFile{edit.path, edit.before, std::nullopt});
            continue;
        }
        std::string text = *edit.after;
        if (edit.path.ends_with(".scene.json")) {
            auto formatted = world::format_scene(session.components(), text, reader);
            if (!formatted) {
                // Formatting loads the scene, so the open scene's text fails here first.
                if (mirrors_open_scene && edit.path == open_scene) {
                    return would_not_load(formatted.error().message);
                }
                return Reply::failure(formatted.error());
            }
            text = std::move(formatted).value();
        } else if (edit.path.ends_with(".prefab.json")) {
            auto formatted = world::format_prefab(session.components(), text, reader);
            if (!formatted) {
                return Reply::failure(formatted.error());
            }
            text = std::move(formatted).value();
        }
        if (mirrors_open_scene && edit.path == open_scene) {
            auto parsed = json::parse(text);
            if (!parsed) {
                return Reply::failure(parsed.error());
            }
            mirror_scene = std::move(parsed).value();
        } else if (rewrites_open_scene && edit.path == open_scene) {
            auto parsed = json::parse(text);
            if (!parsed) {
                return Reply::failure(parsed.error());
            }
            rewritten_scene = std::move(parsed).value();
        }
        writes.push_back(PendingFile{edit.path, edit.before, std::move(text)});
    }

    for (const PendingFile& write : writes) {
        if (write.after.has_value()) {
            if (auto staged = session.stage_file(write.path, *write.after); !staged) {
                return Reply::failure(staged.error());
            }
        } else {
            if (auto removed = session.stage_remove(write.path); !removed) {
                return Reply::failure(removed.error());
            }
        }
        session.add_undo_file(write.path, write.before, write.after);
    }
    // Load the new world on a scratch world that reads through the staged files, so a prefab this
    // revert puts back is found, then put it in place: restoring reads no files and can't fail.
    if (auto current = plan.scenes.find(open_scene); current != plan.scenes.end()) {
        const Session::SavedWorld saved = session.save();
        world::World scratch(session.components());
        scratch.set_file_reader(project_reader(session));
        auto loaded = world::restore_scene(scratch, current->second, saved.links);
        if (!loaded) {
            return would_not_load(loaded.error().message);
        }
        session.restore(Session::SavedWorld{world::save_scene(scratch), scratch.prefab_links()});
    }
    if (rewritten_scene.has_value()) {
        // The world is the file's when they match, as after a save; else it is unsaved, even
        // when this revert left the world itself as it was.
        world::World scratch(session.components());
        scratch.set_file_reader(project_reader(session));
        auto loaded = world::load_scene(scratch, *rewritten_scene);
        if (!loaded) {
            return would_not_load(loaded.error().message);
        }
        session.set_saved_world(world::save_scene(scratch));
    }
    if (mirror_scene.has_value()) {
        world::World scratch(session.components());
        scratch.set_file_reader(project_reader(session));
        auto loaded = world::load_scene(scratch, *mirror_scene);
        if (!loaded) {
            return would_not_load(loaded.error().message);
        }
        session.restore(Session::SavedWorld{world::save_scene(scratch), scratch.prefab_links()});
        session.set_scene_path(open_scene);
    }
    if (!dry_run && plan.scenes.empty() && plan.files.empty()) {
        session.mark_unchanged();
    }
    json::Array full_ids;
    for (const std::string& id : plan.entries) {
        full_ids.emplace_back(id);
    }
    session.set_history_extra(json::Object{{"reverts", std::move(full_ids)}});

    json::Array reverted;
    for (const std::string& id : plan.entries) {
        reverted.emplace_back(ids.of(id));
    }
    json::Array scenes;
    for (const auto& [scene, value] : plan.scenes) {
        (void)value;
        scenes.emplace_back(scene);
    }
    json::Array files;
    for (const history::FileEdit& edit : plan.files) {
        files.emplace_back(edit.path);
    }
    json::Object result;
    result["reverted"] = std::move(reverted);
    result["scenes"] = std::move(scenes);
    result["files"] = std::move(files);
    if (dry_run && !plan.conflicts.empty()) {
        result["conflicts"] = std::move(conflicts).value();
    }
    return Reply::success(json::Value(std::move(result)));
}

Reply history_restore(Session& session, const json::Value& params) {
    if (session.depth() > 1) {
        return Reply::failure(code::kInvalidArgument, "history.restore can't run inside a batch");
    }
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    if (recorder->paused()) {
        return Reply::failure(code::kInvalidArgument, "restores wait until the game stops playing");
    }
    const history::Store& store = recorder->store();

    // Which snapshot (Decision 5), and which paths.
    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return Reply::failure(listed.error());
    }
    std::vector<std::string> all_ids;
    all_ids.reserve(listed.value().size());
    for (const history::SnapshotInfo& item : listed.value()) {
        all_ids.push_back(item.id);
    }
    const history::ShortIds ids(std::move(all_ids));
    const json::Value* name = params.find("snapshot");
    const SnapshotResolution resolved = resolve_snapshot(
        listed.value(), ids, name != nullptr && name->is_string() ? name->as_string() : "");
    if (!resolved.ok) {
        return resolved.failure;
    }
    const history::SnapshotInfo& info = resolved.info;
    std::vector<std::string> paths;
    if (const json::Value* given = params.find("paths"); given != nullptr && given->is_array()) {
        for (std::size_t i = 0; i < given->as_array().size(); ++i) {
            const json::Value& item = given->as_array()[i];
            const std::string path = item.is_string() ? item.as_string() : std::string();
            if (const std::string problem = history::restore_path_problem(path); !problem.empty()) {
                return param_error(code::kInvalidArgument, "/paths/" + std::to_string(i), problem);
            }
            paths.push_back(path);
        }
    }
    if (info.dropped && !paths.empty()) {
        return param_error(code::kInvalidArgument, "/paths",
                           "a dropped world has no files; restore it without paths");
    }
    const auto loaded_manifest = history::load_snapshot(store, info);
    if (!loaded_manifest) {
        return Reply::failure(loaded_manifest.error());
    }
    const json::Value& manifest = loaded_manifest.value();

    // The files to put back. A dropped world has none, and its empty file list is no snapshot
    // of the project.
    history::RestorePlan plan;
    if (!info.dropped) {
        const auto now_hashes = recorder->tracked_hashes(false);
        if (!now_hashes) {
            return Reply::failure(now_hashes.error());
        }
        auto planned = history::plan_restore(
            store, manifest, now_hashes.value(), paths,
            [&session](const std::string& path) { return session.read_project_file(path); },
            [recorder](std::string_view path) { return recorder->ignored(path); });
        if (!planned) {
            return Reply::failure(planned.error());
        }
        plan = std::move(planned).value();
    }

    // Hot reload doesn't reload an open scene, so another session with a scene open that this
    // restore writes would save its old world over it: refuse, naming the session.
    const history::Writer self = recorder->writer();
    for (const history::OpenScene& open : history::open_scenes(recorder->options().project_root)) {
        if (open.scene.empty() || open.session == self.session) {
            continue;
        }
        const bool written = std::ranges::any_of(
            plan.files, [&](const history::FileEdit& edit) { return edit.path == open.scene; });
        if (written) {
            json::Object data;
            data["scene"] = open.scene;
            data["session"] = open.session;
            data["client"] = open.client;
            return Reply::failure(code::kConflict,
                                  "\"" + open.scene + "\" is open in session " + open.session +
                                      " (" + open.client + "); close it there before restoring it",
                                  json::Value(std::move(data)));
        }
    }

    // What the world becomes (Decisions 13 and 14), settled before anything is staged: the scene
    // file the opened scene had before is the base its entry's diff starts from.
    const json::Value* world_entry = manifest.find("world");
    const bool has_world = world_entry != nullptr && world_entry->is_object();
    const std::string open_scene = session.scene_path();
    std::string target_scene;
    bool target_unsaved = false;
    const auto read_base = [&](const std::string& scene) -> Result<json::Value> {
        if (scene.empty()) {
            return json::Value();
        }
        auto text = session.read_project_file(scene);
        if (!text) {
            return text.error();
        }
        if (!text.value().has_value()) {
            return json::Value();
        }
        auto parsed = json::parse(*text.value());
        if (!parsed) {
            return json::Value();
        }
        return std::move(parsed).value();
    };
    enum class WorldAction : std::uint8_t { Keep, Open, Reload, MarkUnsaved };
    WorldAction action = WorldAction::Keep;
    std::string reload_text; // the open scene's file as this restore writes it
    if (has_world && paths.empty()) {
        action = WorldAction::Open;
        target_scene = json::string_at(*world_entry, "scene");
        const json::Value* unsaved = world_entry->find("unsaved");
        target_unsaved = unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool();
        // A manifest from a teammate or by hand could name any path as the world's scene, and the
        // next scene.save would write there.
        if (!target_scene.empty()) {
            std::string problem = history::restore_path_problem(target_scene);
            if (problem.empty() && !target_scene.ends_with(".scene.json")) {
                problem = "the path is not a .scene.json file";
            }
            // The history never tracks these paths, so a scene saved there could never be
            // restored or reverted; the store's own folder is one of them.
            if (problem.empty() && recorder->ignored(target_scene)) {
                problem = "the history ignores that path";
            }
            if (!problem.empty()) {
                return param_error(code::kInvalidArgument, "/snapshot",
                                   "the snapshot's world names the scene \"" + target_scene +
                                       "\", which can't be opened: " + problem);
            }
        }
    } else if (!open_scene.empty()) {
        const auto written = std::ranges::find(plan.files, open_scene, &history::FileEdit::path);
        if (written != plan.files.end()) {
            const std::optional<std::string>& text = written->after;
            if (text.has_value()) {
                action = WorldAction::Reload;
                reload_text = *text;
            } else {
                action = WorldAction::MarkUnsaved;
                target_unsaved = true;
            }
            target_scene = open_scene;
        }
    }
    const auto base = read_base(target_scene);
    if (!base) {
        return Reply::failure(base.error());
    }

    for (const history::FileEdit& edit : plan.files) {
        if (edit.after.has_value()) {
            if (auto staged = session.stage_file(edit.path, *edit.after); !staged) {
                return Reply::failure(staged.error());
            }
        } else if (auto removed = session.stage_remove(edit.path); !removed) {
            return Reply::failure(removed.error());
        }
        session.add_undo_file(edit.path, edit.before, edit.after);
    }

    // The world is loaded on a scratch world that reads through the staged files, so a prefab
    // this restore writes is the one the world uses.
    const auto load = [&](const json::Value& scene) -> Result<Session::SavedWorld> {
        world::World scratch(session.components());
        scratch.set_file_reader(project_reader(session));
        if (auto loaded = world::load_scene(scratch, scene); !loaded) {
            return loaded.error();
        }
        return Session::SavedWorld{world::save_scene(scratch), scratch.prefab_links()};
    };
    json::Value world_reply;
    if (action == WorldAction::Open || action == WorldAction::Reload) {
        json::Value content;
        if (action == WorldAction::Open) {
            auto object = store.get(json::string_at(*world_entry, "object"));
            if (!object) {
                return Reply::failure(object.error());
            }
            auto parsed = json::parse(object.value());
            if (!parsed) {
                return Reply::failure(parsed.error());
            }
            content = std::move(parsed).value();
        } else {
            auto parsed = json::parse(reload_text);
            if (!parsed) {
                return Reply::failure(parsed.error());
            }
            content = std::move(parsed).value();
        }
        const auto saved = load(content);
        if (!saved) {
            return Reply::failure(code::kConflict,
                                  "the world to restore would not load: " + saved.error().message);
        }
        if (auto opened =
                session.open_world(saved.value(), target_scene, target_unsaved, base.value());
            !opened) {
            return Reply::failure(opened.error());
        }
        if (!target_unsaved) {
            session.set_scene_path(target_scene);
        }
    } else if (action == WorldAction::MarkUnsaved) {
        if (auto opened = session.open_world(session.save(), target_scene, true, base.value());
            !opened) {
            return Reply::failure(opened.error());
        }
    }
    if (action != WorldAction::Keep) {
        world_reply["scene"] = target_scene;
        world_reply["unsaved"] = target_unsaved;
        world_reply["reopened"] = action == WorldAction::Open || action == WorldAction::Reload;
    }
    session.set_history_extra(json::Object{{"restores", json::Array{info.id}}});

    std::int64_t written_count = 0;
    std::int64_t removed_count = 0;
    json::Array shown;
    for (const history::FileEdit& edit : plan.files) {
        if (edit.after.has_value()) {
            ++written_count;
        } else {
            ++removed_count;
        }
        if (shown.size() < 50) {
            shown.emplace_back(edit.path);
        }
    }
    json::Object files;
    files["written"] = written_count;
    files["removed"] = removed_count;
    files["paths"] = std::move(shown);
    json::Object result;
    result["snapshot"] = ids.of(info.id);
    result["label"] = info.label;
    result["files"] = std::move(files);
    result["world"] = std::move(world_reply);
    return Reply::success(json::Value(std::move(result)));
}

enum class DiffKind : std::uint8_t { Snapshot, History };

struct DiffTarget {
    bool ok = false;
    Reply failure;
    DiffKind kind = DiffKind::Snapshot;
    history::SnapshotInfo snapshot;
    IdResolution entry;
};

bool all_hex_lower(std::string_view raw, std::string& lowered) {
    if (raw.size() < 4) {
        return false;
    }
    lowered.clear();
    lowered.reserve(raw.size());
    for (const char c : raw) {
        const auto byte = static_cast<unsigned char>(c);
        if (std::isxdigit(byte) == 0) {
            return false;
        }
        lowered.push_back(static_cast<char>(std::tolower(byte)));
    }
    return true;
}

DiffTarget resolve_diff_target(const std::vector<history::SnapshotInfo>& snapshots,
                               const history::ShortIds& snapshot_ids,
                               const std::vector<history::Change>& changes,
                               const history::ShortIds& entry_ids, std::string_view raw,
                               std::string_view path) {
    DiffTarget out;
    std::string lowered;
    const bool hex = all_hex_lower(raw, lowered);
    if (hex) {
        const std::vector<std::string_view> snapshot_matches = snapshot_ids.starting_with(lowered);
        const std::vector<std::string_view> entry_matches = entry_ids.starting_with(lowered);
        if (!snapshot_matches.empty() && !entry_matches.empty()) {
            std::string message = "\"" + std::string(raw) + "\" matches " +
                                  std::to_string(snapshot_matches.size()) + " snapshots and " +
                                  std::to_string(entry_matches.size()) + " changes or entries: ";
            std::size_t shown = 0;
            for (const std::string_view id : snapshot_matches) {
                if (shown == 5) {
                    break;
                }
                if (shown > 0) {
                    message += ", ";
                }
                message += snapshot_ids.of(id);
                ++shown;
            }
            for (const std::string_view id : entry_matches) {
                if (shown == 5) {
                    break;
                }
                if (shown > 0) {
                    message += ", ";
                }
                message += entry_ids.of(id);
                ++shown;
            }
            if (snapshot_matches.size() + entry_matches.size() > 5) {
                message += ", ...";
            }
            out.failure = param_error(code::kInvalidArgument, path, message);
            return out;
        }
    }
    const history::SnapshotMatch match = history::find_snapshot(snapshots, raw);
    if (match.found != nullptr) {
        out.ok = true;
        out.kind = DiffKind::Snapshot;
        out.snapshot = *match.found;
        return out;
    }
    if (!match.candidates.empty()) {
        std::string message = "\"" + std::string(raw) + "\" matches several snapshots: ";
        for (std::size_t i = 0; i < match.candidates.size(); ++i) {
            if (i > 0) {
                message += ", ";
            }
            message +=
                snapshot_ids.of(match.candidates[i]->id) + " (" + match.candidates[i]->label + ")";
        }
        out.failure = param_error(code::kInvalidArgument, path, message);
        return out;
    }
    const IdResolution resolved = resolve_id(changes, entry_ids, raw);
    if (resolved.ok) {
        out.ok = true;
        out.kind = DiffKind::History;
        out.entry = resolved;
        return out;
    }
    if (!hex) {
        std::string message =
            "no snapshot, change or entry is named or numbered \"" + std::string(raw) + "\"";
        if (!match.suggestion.empty()) {
            message += "; did you mean \"" + match.suggestion + "\"?";
        }
        out.failure = param_error(code::kNotFound, path, message);
        return out;
    }
    out.failure = param_error(resolved.failure.code, path, resolved.failure.message);
    return out;
}

struct DiffPosition {
    bool found = false;
    std::size_t value = 0;
};

DiffPosition last_entry_position(const IdResolution& resolution,
                                 const std::map<std::string, std::size_t, std::less<>>& positions) {
    DiffPosition best;
    for (const history::Entry* entry : resolution.entries) {
        const auto found = positions.find(entry->id);
        if (found != positions.end() && (!best.found || found->second > best.value)) {
            best.found = true;
            best.value = found->second;
        }
    }
    return best;
}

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

struct DiffScene {
    std::set<std::string, std::less<>> added;
    std::set<std::string, std::less<>> removed;
    std::map<std::string,
             std::map<std::string, std::map<std::string, DiffFieldPair, std::less<>>, std::less<>>,
             std::less<>>
        changed;
};

Reply history_diff(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const history::Store& store = recorder->store();
    const auto snapshots_result = history::list_snapshots(store);
    if (!snapshots_result) {
        return Reply::failure(snapshots_result.error());
    }
    const std::vector<history::SnapshotInfo>& snapshots = snapshots_result.value();
    std::vector<std::string> snapshot_full_ids;
    snapshot_full_ids.reserve(snapshots.size());
    for (const history::SnapshotInfo& info : snapshots) {
        snapshot_full_ids.push_back(info.id);
    }
    const history::ShortIds snapshot_ids(std::move(snapshot_full_ids));
    const auto changes_result = history::read_changes(store);
    if (!changes_result) {
        return Reply::failure(changes_result.error());
    }
    const std::vector<history::Change>& changes = changes_result.value();
    const history::ShortIds entry_ids(all_entry_ids(changes));

    const json::Value* from_value = params.find("from");
    const std::string from_raw =
        from_value != nullptr && from_value->is_string() ? from_value->as_string() : std::string();
    const DiffTarget from =
        resolve_diff_target(snapshots, snapshot_ids, changes, entry_ids, from_raw, "/from");
    if (!from.ok) {
        return from.failure;
    }
    bool values = false;
    if (const json::Value* given = params.find("values"); given != nullptr && given->is_bool()) {
        values = given->as_bool();
    }
    const json::Value* to_value = params.find("to");
    const bool has_to = to_value != nullptr && to_value->is_string();
    DiffTarget to;
    bool to_now = false;
    if (!has_to) {
        if (from.kind == DiffKind::Snapshot) {
            to_now = true;
        } else {
            const std::vector<const history::Entry*> ordered = history::ordered_entries(changes);
            if (ordered.empty()) {
                return Reply::failure(code::kNotFound, "there are no history entries to compare");
            }
            to.ok = true;
            to.kind = DiffKind::History;
            to.entry.ok = true;
            to.entry.entries.push_back(ordered.back());
        }
    } else {
        to = resolve_diff_target(snapshots, snapshot_ids, changes, entry_ids, to_value->as_string(),
                                 "/to");
        if (!to.ok) {
            return to.failure;
        }
        if (to.kind != from.kind) {
            return param_error(code::kInvalidArgument, "/to",
                               "compare a snapshot with a snapshot, or an entry with an entry");
        }
    }

    if (from.kind == DiffKind::Snapshot) {
        const auto from_manifest = history::load_snapshot(store, from.snapshot);
        if (!from_manifest) {
            return Reply::failure(from_manifest.error());
        }
        const auto from_side = snapshot_side(store, from_manifest.value());
        if (!from_side) {
            return Reply::failure(from_side.error());
        }
        SnapshotSide to_side;
        std::string to_label;
        if (to_now) {
            auto hashes = recorder->tracked_hashes(false);
            if (!hashes) {
                return Reply::failure(hashes.error());
            }
            to_side.files = std::move(hashes).value();
            if (!session.scene_path().empty() || session.unsaved()) {
                to_side.world = history::SnapshotWorld{session.scene_path(), session.unsaved(),
                                                       session.save().scene};
            }
            to_side.read =
                [&session](const std::string& path) -> Result<std::optional<std::string>> {
                return session.read_project_file(path);
            };
            to_label = "now";
        } else {
            const auto to_manifest = history::load_snapshot(store, to.snapshot);
            if (!to_manifest) {
                return Reply::failure(to_manifest.error());
            }
            auto to_loaded = snapshot_side(store, to_manifest.value());
            if (!to_loaded) {
                return Reply::failure(to_loaded.error());
            }
            to_side = std::move(to_loaded).value();
            to_label = snapshot_ids.of(to.snapshot.id);
        }
        const auto diff = diff_sides(from_side.value(), to_side, session.components());
        if (!diff) {
            return Reply::failure(diff.error());
        }
        json::Object result;
        result["from"] = snapshot_ids.of(from.snapshot.id);
        result["to"] = std::move(to_label);
        if (diff.value().is_object()) {
            for (const auto& [key, value] : diff.value().as_object()) {
                result[key] = value;
            }
        }
        return Reply::success(json::Value(std::move(result)));
    }

    const std::string from_short = entry_ids.of(from.entry.entries.front()->id);
    const std::string to_short = entry_ids.of(to.entry.entries.front()->id);
    const std::vector<const history::Entry*> ordered = history::ordered_entries(changes);
    std::map<std::string, std::size_t, std::less<>> positions;
    for (std::size_t i = 0; i < ordered.size(); ++i) {
        positions.emplace(ordered[i]->id, i);
    }
    const DiffPosition from_pos = last_entry_position(from.entry, positions);
    const DiffPosition to_pos = last_entry_position(to.entry, positions);
    if (!from_pos.found || !to_pos.found) {
        return Reply::failure(code::kNotFound, "the entry could not be read back");
    }
    if (to_pos.value < from_pos.value) {
        return param_error(code::kInvalidArgument, "/to", "\"to\" is older than \"from\"");
    }

    std::map<DiffFieldKey, DiffFieldPair> field_pairs;
    std::map<std::string, DiffFilePair, std::less<>> file_pairs;
    std::map<std::string, std::set<std::string, std::less<>>, std::less<>> added_ids;
    std::map<std::string, std::set<std::string, std::less<>>, std::less<>> removed_ids;
    std::int64_t entry_count = 0;
    if (to_pos.value > from_pos.value) {
        for (std::size_t i = from_pos.value + 1; i <= to_pos.value; ++i) {
            const history::Entry* entry = ordered[i];
            ++entry_count;
            const json::Value& line = entry->line;
            if (const json::Value* world = line.find("world");
                world != nullptr && world->is_object()) {
                const std::string scene = json::string_at(*world, "scene");
                if (const json::Value* added = world->find("added");
                    added != nullptr && added->is_object()) {
                    for (const auto& [id, form] : added->as_object()) {
                        (void)form;
                        added_ids[scene].insert(id);
                        removed_ids[scene].erase(id);
                    }
                }
                if (const json::Value* removed = world->find("removed");
                    removed != nullptr && removed->is_object()) {
                    for (const auto& [id, form] : removed->as_object()) {
                        (void)form;
                        removed_ids[scene].insert(id);
                        added_ids[scene].erase(id);
                    }
                }
                if (const json::Value* changed = world->find("changed");
                    changed != nullptr && changed->is_object()) {
                    for (const auto& [id, components] : changed->as_object()) {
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
                                DiffFieldKey key{scene, id, component, pointer};
                                const auto found = field_pairs.find(key);
                                if (found == field_pairs.end()) {
                                    DiffFieldPair created;
                                    if (const json::Value* before = pair.find("before");
                                        before != nullptr) {
                                        created.before = *before;
                                    }
                                    if (const json::Value* after = pair.find("after");
                                        after != nullptr) {
                                        created.after = *after;
                                    }
                                    field_pairs.emplace(std::move(key), std::move(created));
                                } else {
                                    if (const json::Value* after = pair.find("after");
                                        after != nullptr) {
                                        found->second.after = *after;
                                    } else {
                                        found->second.after.reset();
                                    }
                                }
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

    std::vector<std::string> added_files;
    std::vector<std::string> removed_files;
    std::vector<ChangedFileLines> changed_files;
    for (const auto& [path, pair] : file_pairs) {
        if (pair.before == pair.after) {
            continue;
        }
        const std::optional<std::string>& before_hash = pair.before;
        const std::optional<std::string>& after_hash = pair.after;
        if (!before_hash.has_value() && after_hash.has_value()) {
            added_files.push_back(path);
        } else if (before_hash.has_value() && !after_hash.has_value()) {
            removed_files.push_back(path);
        } else if (before_hash.has_value() && after_hash.has_value()) {
            const auto before_bytes = store.get(*before_hash);
            if (!before_bytes) {
                return Reply::failure(before_bytes.error());
            }
            const auto after_bytes = store.get(*after_hash);
            if (!after_bytes) {
                return Reply::failure(after_bytes.error());
            }
            const auto [plus, minus] =
                history::line_counts(before_bytes.value(), after_bytes.value());
            changed_files.push_back(ChangedFileLines{path, plus, minus});
        }
    }

    std::map<std::string, DiffScene, std::less<>> scene_accum;
    for (const auto& [scene, ids] : added_ids) {
        for (const std::string& id : ids) {
            scene_accum[scene].added.insert(id);
        }
    }
    for (const auto& [scene, ids] : removed_ids) {
        for (const std::string& id : ids) {
            if (!added_ids.contains(scene) || !added_ids.at(scene).contains(id)) {
                scene_accum[scene].removed.insert(id);
            }
        }
    }
    for (auto& [key, pair] : field_pairs) {
        if (pair.before == pair.after) {
            continue;
        }
        scene_accum[key.scene].changed[key.entity][key.component][key.pointer] = std::move(pair);
    }

    json::Object scenes_out;
    for (const auto& [scene, accum] : scene_accum) {
        if (accum.added.empty() && accum.removed.empty() && accum.changed.empty()) {
            continue;
        }
        json::Object scene_obj;
        if (!accum.added.empty()) {
            json::Array ids;
            for (const std::string& id : accum.added) {
                if (ids.size() == kDiffListLimit) {
                    break;
                }
                ids.emplace_back(id);
            }
            scene_obj["added"] = std::move(ids);
        }
        if (!accum.removed.empty()) {
            json::Array ids;
            for (const std::string& id : accum.removed) {
                if (ids.size() == kDiffListLimit) {
                    break;
                }
                ids.emplace_back(id);
            }
            scene_obj["removed"] = std::move(ids);
        }
        if (!accum.changed.empty()) {
            json::Object changed_out;
            for (const auto& [id, components] : accum.changed) {
                json::Object components_out;
                for (const auto& [component, pointers] : components) {
                    if (!values) {
                        json::Array list;
                        for (const auto& [pointer, pair] : pointers) {
                            (void)pair;
                            if (list.size() == kDiffListLimit) {
                                break;
                            }
                            list.emplace_back(pointer);
                        }
                        components_out[component] = std::move(list);
                    } else {
                        json::Object list;
                        for (const auto& [pointer, pair] : pointers) {
                            if (list.size() == kDiffListLimit) {
                                break;
                            }
                            json::Value before;
                            const std::optional<json::Value>& before_value = pair.before;
                            if (before_value.has_value()) {
                                auto resolved = resolve_object_refs(store, *before_value);
                                if (!resolved) {
                                    return Reply::failure(resolved.error());
                                }
                                before = std::move(resolved).value();
                            }
                            json::Value after;
                            const std::optional<json::Value>& after_value = pair.after;
                            if (after_value.has_value()) {
                                auto resolved = resolve_object_refs(store, *after_value);
                                if (!resolved) {
                                    return Reply::failure(resolved.error());
                                }
                                after = std::move(resolved).value();
                            }
                            json::Array span;
                            span.push_back(std::move(before));
                            span.push_back(std::move(after));
                            list[pointer] = json::Value(std::move(span));
                        }
                        components_out[component] = std::move(list);
                    }
                }
                changed_out[id] = std::move(components_out);
            }
            scene_obj["changed"] = std::move(changed_out);
        }
        scenes_out[scene] = std::move(scene_obj);
    }

    json::Object result;
    result["from"] = from_short;
    result["to"] = to_short;
    result["entries"] = entry_count;
    result["files"] = files_diff_json(added_files, removed_files, changed_files);
    result["scenes"] = json::Value(std::move(scenes_out));
    return Reply::success(json::Value(std::move(result)));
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
            "files touched. Filter by client, entity, path or since; page with limit and before. "
            "snapshots: true lists snapshots instead (limit, since and before page them).",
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
                json::Value snapshots;
                snapshots["type"] = "boolean";
                snapshots["default"] = false;
                snapshots["description"] =
                    "List snapshots and dropped worlds, newest first, in place of changes; limit, "
                    "since and before (a snapshot ID, as next gives) apply, client, entity and "
                    "path don't.";
                schema["properties"]["snapshots"] = std::move(snapshots);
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
                schema["properties"]["id"] = id_param;
                schema["properties"]["values"] = std::move(values_param);
                schema["properties"]["full"] = std::move(full_param);
                schema["required"] = json::Array{"id"};
                return schema;
            }(),
        .handler = history_show,
    });

    registry.add({
        .name = "history.diff",
        .description = "What differs between two snapshots, or two history entries or changes.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                json::Value from = string_param(
                    "A snapshot's ID, prefix, start or label, or a change's or entry's ID or "
                    "prefix.");
                from["minLength"] = 1;
                from["maxLength"] = 200;
                json::Value to = string_param(
                    "The other side: a snapshot or an entry of the same kind; default now for a "
                    "snapshot, or the newest entry.");
                to["minLength"] = 1;
                to["maxLength"] = 200;
                json::Value values;
                values["type"] = "boolean";
                values["default"] = false;
                values["description"] =
                    "For entries, give each changed pointer's before and after values (cut to "
                    "4,096 bytes) instead of only the pointer.";
                schema["properties"]["from"] = std::move(from);
                schema["properties"]["to"] = std::move(to);
                schema["properties"]["values"] = std::move(values);
                schema["required"] = json::Array{"from"};
                return schema;
            }(),
        .handler = history_diff,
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

    json::Value snapshot_label =
        string_param("What the snapshot is for, 1 to 200 characters, such as before the refactor.");
    snapshot_label["minLength"] = 1;
    snapshot_label["maxLength"] = 200;
    json::Value snapshot_frame;
    snapshot_frame["type"] = "boolean";
    snapshot_frame["default"] = true;
    snapshot_frame["description"] = "Keep a small picture of the world (at most 480 px on a side).";
    registry.add({
        .name = "history.snapshot",
        .description = "Keeps the whole project (files, the open world even unsaved, a frame) in "
                       "the history; history.restore puts it back.",
        .capabilities = {Capability::Edit},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["label"] = std::move(snapshot_label);
                schema["properties"]["frame"] = std::move(snapshot_frame);
                schema["required"] = json::Array{"label"};
                return schema;
            }(),
        .handler = history_snapshot,
    });

    json::Value restore_snapshot = string_param(
        "A snapshot's ID or unique prefix (4 or more hex digits), start, or its exact label (the "
        "newest wins); history.log with snapshots lists them, dropped worlds included.");
    restore_snapshot["minLength"] = 1;
    restore_snapshot["maxLength"] = 200;
    json::Value restore_paths;
    restore_paths["type"] = "array";
    restore_paths["minItems"] = 1;
    restore_paths["maxItems"] = 1000;
    restore_paths["items"] = string_param("A project file or folder, relative to the project.");
    restore_paths["description"] =
        "Put back only these files and folders; the open world is reloaded only if one writes its "
        "scene file. Not for a dropped world.";
    registry.add({
        .name = "history.restore",
        .description = "Puts a history snapshot back (files and its world) as one undo step; paths "
                       "limits it to some files.",
        .capabilities = {Capability::Edit, Capability::Filesystem},
        .effect = Effect::Edit,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["snapshot"] = std::move(restore_snapshot);
                schema["properties"]["paths"] = std::move(restore_paths);
                schema["required"] = json::Array{"snapshot"};
                return schema;
            }(),
        .handler = history_restore,
    });

    json::Value include_later;
    include_later["type"] = "boolean";
    include_later["default"] = false;
    include_later["description"] =
        "Also revert the later entries that block this one, newest first.";
    json::Value entry_param;
    entry_param["type"] = "boolean";
    entry_param["default"] = false;
    entry_param["description"] = "Treat id as one entry's, even where it is also its change's.";
    registry.add({
        .name = "history.revert",
        .description =
            "Reverses a history change or entry on the project as it is now, as one undo step. "
            "Refuses with the conflicts and the later entries that block them; include_later "
            "reverts those first.",
        .capabilities = {Capability::Edit, Capability::Filesystem},
        .effect = Effect::Edit,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["id"] = id_param;
                schema["properties"]["include_later"] = std::move(include_later);
                schema["properties"]["entry"] = std::move(entry_param);
                schema["required"] = json::Array{"id"};
                return schema;
            }(),
        .handler = history_revert,
    });
}

} // namespace slash::command
