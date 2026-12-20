#include "slash/command/history.hpp"

#include "history_diff.hpp"
#include "params.hpp"
#include "thumbnail.hpp"

#include "slash/command/schema.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"
#include "slash/core/text.hpp"
#include "slash/history/log.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/revert.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/shared.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/history/text_diff.hpp"
#include "slash/world/scene.hpp"

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace slash::command {
namespace {

constexpr std::size_t kListedNames = 20;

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
    std::string writer;
    std::string machine;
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
        out["writer"] = writer;
        out["machine"] = machine;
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
            if (names.size() == kListedNames) {
                break;
            }
            names.emplace_back(name);
        }
        out["entities"] = std::move(names);
        json::Array paths;
        for (const std::string& path : files) {
            if (paths.size() == kListedNames) {
                break;
            }
            paths.emplace_back(path);
        }
        out["files"] = std::move(paths);
        if (files.size() > kListedNames) {
            out["file_count"] = static_cast<std::int64_t>(files.size());
        }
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
    summary.writer = change.writer.key();
    summary.machine = change.machine;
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

json::Value side_bytes(const FileSide& side) {
    return side.state == FileSide::State::Present
               ? json::Value(static_cast<std::int64_t>(side.bytes.size()))
               : json::Value();
}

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

json::Object snapshot_item(const history::SnapshotInfo& info, const history::ShortIds& ids) {
    json::Object item;
    item["id"] = ids.of(info.id);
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
    return item;
}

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
        last_id = ids.of(info.id);
        items.emplace_back(snapshot_item(info, ids));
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
    auto change_log = history::read_change_log(recorder->store());
    if (!change_log) {
        return Reply::failure(change_log.error());
    }
    const std::vector<history::Change>& all = change_log.value()->changes;
    const history::ShortIds& ids = change_log.value()->ids;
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
    std::size_t start = all.size();
    if (const json::Value* before = params.find("before");
        before != nullptr && before->is_string()) {
        const IdResolution resolved = resolve_id(all, ids, before->as_string());
        if (!resolved.ok) {
            return param_error(resolved.failure.code, "/before", resolved.failure.message);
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

Reply show_snapshot(history::Recorder& recorder, const json::Value& params);
bool names_snapshot(const history::Store& store, std::string_view raw);

Reply history_show(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const json::Value* id_value = params.find("id");
    const json::Value* snapshot_value = params.find("snapshot");
    if (id_value != nullptr && snapshot_value != nullptr) {
        return param_error(code::kInvalidArgument, "/snapshot",
                           "give id (a change or entry) or snapshot, not both");
    }
    if (snapshot_value != nullptr) {
        if (const json::Value* full = params.find("full");
            full != nullptr && full->is_bool() && full->as_bool()) {
            return param_error(
                code::kInvalidArgument, "/full",
                "full applies to a change; history.diff compares a snapshot's files");
        }
        if (const json::Value* values = params.find("values");
            values != nullptr && values->is_bool() && !values->as_bool()) {
            return param_error(
                code::kInvalidArgument, "/values",
                "values applies to a change; a snapshot's files are listed as paths already");
        }
        return show_snapshot(*recorder, params);
    }
    if (id_value == nullptr) {
        return param_error(code::kInvalidArgument, "/id",
                           "history.show needs an id (a change or entry) or a snapshot");
    }
    if (const json::Value* frame = params.find("frame");
        frame != nullptr && frame->is_bool() && frame->as_bool()) {
        return param_error(code::kInvalidArgument, "/frame",
                           "frame is a snapshot's picture; use it with snapshot, not id");
    }
    const std::string raw = id_value->is_string() ? id_value->as_string() : std::string();
    auto change_log = history::read_change_log(recorder->store());
    if (!change_log) {
        return Reply::failure(change_log.error());
    }
    const std::vector<history::Change>& all = change_log.value()->changes;
    const history::ShortIds& ids = change_log.value()->ids;
    const IdResolution resolved = resolve_id(all, ids, raw);
    if (!resolved.ok) {
        Reply failed = resolved.failure;
        if (!resolved.ambiguous && names_snapshot(recorder->store(), raw)) {
            failed.message += "; that is a snapshot: pass it as snapshot";
        }
        return failed;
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
    auto change_log = history::read_change_log(store);
    if (!change_log) {
        return Reply::failure(change_log.error());
    }
    auto snapshots = store.snapshot_count();
    if (!snapshots) {
        return Reply::failure(snapshots.error());
    }
    const std::vector<history::Change>& all = change_log.value()->changes;
    const history::ShortIds& ids = change_log.value()->ids;
    json::Object out;
    out["mode"] = mode_name(recorder->options().settings.mode);
    out["dir"] = recorder->options().settings.dir;
    out["machine"] = recorder->machine_name().empty()
                         ? history::short_machine_name(recorder->writer().machine)
                         : recorder->machine_name();
    out["machine_id"] = recorder->writer().machine;
    out["writers"] = static_cast<std::int64_t>(change_log.value()->writers.size());
    out["changes"] = static_cast<std::int64_t>(all.size());
    out["entries"] = change_log.value()->entry_count;
    out["snapshots"] = static_cast<std::int64_t>(snapshots.value());
    out["bytes"] = static_cast<std::int64_t>(store.bytes());
    const history::SharedStatus shared = recorder->shared_status(*change_log.value());
    out["teammates_waiting"] = shared.teammates_waiting;
    out["open_conflicts"] = shared.open_conflicts;
    const history::RemoteStatus remote_status = recorder->remote_status();
    out["remote"] =
        remote_status.remote.empty() ? json::Value(nullptr) : json::Value(remote_status.remote);
    out["remote_error"] =
        remote_status.error.empty() ? json::Value(nullptr) : json::Value(remote_status.error);
    out["last_sync"] = remote_status.last_sync.empty() ? json::Value(nullptr)
                                                       : json::Value(remote_status.last_sync);
    json::Value open;
    if (const std::optional<std::int64_t> number = recorder->open_change(); number.has_value()) {
        const std::int64_t wanted = *number;
        for (const history::Change& change : std::views::reverse(all)) {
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
    const std::string client = session.history_client();
    auto labeled = recorder->label_client(text, client);
    if (!labeled) {
        return Reply::failure(labeled.error());
    }
    const std::int64_t number = labeled.value();
    auto change_log = history::read_change_log(recorder->store());
    if (!change_log) {
        return Reply::failure(change_log.error());
    }
    const std::vector<history::Change>& all = change_log.value()->changes;
    const history::ShortIds& ids = change_log.value()->ids;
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
    auto change_log = history::read_change_log(recorder->store());
    if (!change_log) {
        return Reply::failure(change_log.error());
    }
    const std::vector<history::Change>& all = change_log.value()->changes;
    const history::ShortIds& ids = change_log.value()->ids;
    const IdResolution resolved = resolve_id(all, ids, raw, one_entry);
    if (!resolved.ok) {
        return resolved.failure;
    }
    std::vector<std::string> targets;
    targets.reserve(resolved.entries.size());
    for (const history::Entry* entry : resolved.entries) {
        targets.push_back(entry->id);
    }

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
                continue;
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

history::ShortIds snapshot_short_ids(const std::vector<history::SnapshotInfo>& snapshots) {
    std::vector<std::string> all_ids;
    all_ids.reserve(snapshots.size());
    for (const history::SnapshotInfo& item : snapshots) {
        all_ids.push_back(item.id);
    }
    return history::ShortIds(std::move(all_ids));
}

bool names_snapshot(const history::Store& store, std::string_view raw) {
    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return false;
    }
    const history::ShortIds ids = snapshot_short_ids(listed.value());
    return resolve_snapshot(listed.value(), ids, raw, "/id").ok;
}

constexpr std::size_t kShownSnapshotFiles = 100;

Reply show_snapshot(history::Recorder& recorder, const json::Value& params) {
    const history::Store& store = recorder.store();
    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return Reply::failure(listed.error());
    }
    const history::ShortIds ids = snapshot_short_ids(listed.value());
    const json::Value* name = params.find("snapshot");
    const SnapshotResolution resolved = resolve_snapshot(
        listed.value(), ids, name != nullptr && name->is_string() ? name->as_string() : "",
        "/snapshot");
    if (!resolved.ok) {
        return resolved.failure;
    }
    const history::SnapshotInfo& info = resolved.info;
    const auto loaded = history::load_snapshot(store, info);
    if (!loaded) {
        return Reply::failure(loaded.error());
    }
    const json::Value& manifest = loaded.value();

    std::vector<std::string> paths;
    if (const json::Value* files = manifest.find("files"); files != nullptr && files->is_object()) {
        for (const auto& [path, unused] : files->as_object()) {
            paths.push_back(path);
        }
    }
    std::ranges::sort(paths);
    json::Array listed_paths;
    for (std::size_t i = 0; i < paths.size() && i < kShownSnapshotFiles; ++i) {
        listed_paths.emplace_back(paths[i]);
    }

    json::Object result;
    result["snapshot"] = json::Value(snapshot_item(info, ids));
    result["files"] = std::move(listed_paths);
    result["file_count"] = static_cast<std::int64_t>(paths.size());

    const json::Value* want_frame = params.find("frame");
    const json::Value* frame = manifest.find("frame");
    if (want_frame != nullptr && want_frame->is_bool() && want_frame->as_bool() &&
        frame != nullptr && frame->is_object()) {
        const std::string object = json::string_at(*frame, "object");
        json::Object picture;
        if (!store.has(object)) {
            picture["missing"] = object;
        } else {
            const auto png = store.get(object);
            if (!png) {
                return Reply::failure(png.error());
            }
            result["png"] = base64_encode(png.value());
            for (const char* key : {"width", "height"}) {
                if (const json::Value* size = frame->find(key); size != nullptr) {
                    picture[key] = *size;
                }
            }
        }
        result["frame"] = json::Value(std::move(picture));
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

    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return Reply::failure(listed.error());
    }
    const history::ShortIds ids = snapshot_short_ids(listed.value());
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
    std::string reload_text;
    if (has_world && paths.empty()) {
        action = WorldAction::Open;
        target_scene = json::string_at(*world_entry, "scene");
        const json::Value* unsaved = world_entry->find("unsaved");
        target_unsaved = unsaved != nullptr && unsaved->is_bool() && unsaved->as_bool();
        if (!target_scene.empty()) {
            std::string problem = history::restore_path_problem(target_scene);
            if (problem.empty() && !target_scene.ends_with(".scene.json")) {
                problem = "the path is not a .scene.json file";
            }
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
    const SnapshotResolution snapshot = resolve_snapshot(snapshots, snapshot_ids, raw, path);
    if (snapshot.ok) {
        out.ok = true;
        out.kind = DiffKind::Snapshot;
        out.snapshot = snapshot.info;
        return out;
    }
    if (snapshot.failure.code == code::kInvalidArgument) {
        out.failure = snapshot.failure;
        return out;
    }
    const IdResolution resolved = resolve_id(changes, entry_ids, raw);
    if (resolved.ok) {
        out.ok = true;
        out.kind = DiffKind::History;
        out.entry = resolved;
        return out;
    }
    if (resolved.ambiguous) {
        out.failure = param_error(code::kInvalidArgument, path, resolved.failure.message);
        return out;
    }
    std::string message =
        "no snapshot, change or entry is named or numbered \"" + std::string(raw) + "\"";
    if (!snapshot.suggestion.empty()) {
        message += "; did you mean \"" + snapshot.suggestion + "\"?";
    }
    out.failure = param_error(code::kNotFound, path, message);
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
    const auto changes_result = history::read_change_log(store);
    if (!changes_result) {
        return Reply::failure(changes_result.error());
    }
    const std::vector<history::Change>& changes = changes_result.value()->changes;
    const history::ShortIds& entry_ids = changes_result.value()->ids;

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
    } else if (to_value->as_string() == "now") {
        if (from.kind == DiffKind::Snapshot) {
            to_now = true;
        } else {
            return param_error(
                code::kInvalidArgument, "/to",
                R"("now" compares a snapshot with the project now; entries take another entry at "to")");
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
        return param_error(code::kInvalidArgument, "/to", R"("to" is older than "from")");
    }

    const auto summed = sum_entries(store, ordered, from_pos.value, to_pos.value, values);
    if (!summed) {
        return Reply::failure(summed.error());
    }
    json::Object result;
    result["from"] = from_short;
    result["to"] = to_short;
    if (summed.value().is_object()) {
        for (const auto& [key, value] : summed.value().as_object()) {
            result[key] = value;
        }
    }
    return Reply::success(json::Value(std::move(result)));
}

Reply history_conflicts(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    json::Object result;
    json::Array conflicts_out;
    json::Array superseded_out;
    if (recorder->options().settings.mode == history::Settings::Mode::Shared) {
        const std::string state_path = history::shared_state_path(recorder->options().project_root);
        auto loaded = history::load_shared_state(state_path);
        if (!loaded) {
            return Reply::failure(loaded.error());
        }
        const json::Value* path_filter = params.find("path");
        const std::string wanted_path = path_filter != nullptr && path_filter->is_string()
                                            ? path_filter->as_string()
                                            : std::string();
        for (const history::SharedConflict& conflict : loaded.value().conflicts) {
            if (!wanted_path.empty() && conflict.path != wanted_path) {
                continue;
            }
            json::Object item;
            item["id"] = conflict.id;
            item["kind"] = conflict.kind;
            item["path"] = conflict.path;
            item["scene"] = conflict.scene;
            item["entity"] = conflict.entity;
            item["component"] = conflict.component;
            item["pointer"] = conflict.pointer;
            item["at"] = conflict.at;
            item["base"] = cut_inline(conflict.base);
            item["mine"] = cut_inline(conflict.mine);
            item["theirs"] = cut_inline(conflict.theirs);
            item["mine_entry"] = conflict.mine_entry;
            item["theirs_entry"] = conflict.theirs_entry;
            item["mine_client"] = conflict.mine_client;
            item["theirs_client"] = conflict.theirs_client;
            item["mine_machine"] = conflict.mine_machine;
            item["theirs_machine"] = conflict.theirs_machine;
            conflicts_out.emplace_back(std::move(item));
        }
        for (const history::SupersededResolution& sup : loaded.value().superseded) {
            json::Object item;
            item["conflict"] = sup.conflict;
            item["winner_entry"] = sup.winner_entry;
            item["winner_writer"] = sup.winner_writer;
            item["winner_time"] = sup.winner_time;
            item["loser_entry"] = sup.loser_entry;
            item["loser_writer"] = sup.loser_writer;
            item["loser_time"] = sup.loser_time;
            superseded_out.emplace_back(std::move(item));
        }
    }
    result["conflicts"] = std::move(conflicts_out);
    result["superseded"] = std::move(superseded_out);
    return Reply::success(json::Value(std::move(result)));
}

Reply history_resolve(Session& session, const json::Value& params) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const json::Value* conflict_val = params.find("conflict");
    const std::string query = conflict_val != nullptr && conflict_val->is_string()
                                  ? conflict_val->as_string()
                                  : std::string();
    const json::Value* take_val = params.find("take");
    const json::Value* value_val = params.find("value");
    const bool has_take = take_val != nullptr;
    const bool has_value = value_val != nullptr;
    if (has_take == has_value) {
        return param_error(code::kInvalidArgument, "/take",
                           has_take ? "give take or value, not both"
                                    : R"(give take ("mine", "theirs", or a value) or value)");
    }

    history::ResolveChoice choice;
    std::string choice_label = "value";
    if (has_value) {
        choice.mode = history::ResolveChoice::Mode::Value;
        choice.value = *value_val;
        choice.error_path = "/value";
    } else if (take_val->is_string() && take_val->as_string() == "mine") {
        choice.mode = history::ResolveChoice::Mode::Mine;
        choice.error_path = "/take";
        choice_label = "mine";
    } else if (take_val->is_string() && take_val->as_string() == "theirs") {
        choice.mode = history::ResolveChoice::Mode::Theirs;
        choice.error_path = "/take";
        choice_label = "theirs";
    } else {
        choice.mode = history::ResolveChoice::Mode::Value;
        choice.value = *take_val;
        choice.error_path = "/take";
    }

    const std::string project_root = recorder->options().project_root;
    const std::string state_path = history::shared_state_path(project_root);
    auto loaded = history::load_shared_state(state_path);
    if (!loaded) {
        return Reply::failure(loaded.error());
    }
    const history::SharedState& state = loaded.value();
    const history::ConflictMatch match = history::find_conflict(state, query);
    if (match.found == nullptr) {
        json::Object data;
        data["path"] = "/conflict";
        if (match.ambiguous) {
            json::Array ids;
            for (const history::SharedConflict* item : match.matches) {
                ids.emplace_back(item->id);
            }
            data["matches"] = std::move(ids);
        }
        return Reply::failure(code::kInvalidArgument, match.message, json::Value(std::move(data)));
    }
    const history::SharedConflict conflict = *match.found;

    auto planned = history::plan_resolution(project_root, recorder->store(), conflict, choice);
    if (!planned) {
        if (planned.error().code == ErrorCode::InvalidArgument) {
            return param_error(code::kInvalidArgument, choice.error_path, planned.error().message);
        }
        return Reply::failure(planned.error());
    }
    history::ResolvePlan plan = std::move(planned).value();

    const std::optional<std::string> after_bytes =
        plan.remove_file ? std::nullopt : std::optional<std::string>(plan.content_bytes);
    const bool disk_changes = plan.before_bytes != after_bytes;
    const std::string open_scene = session.scene_path();
    const bool open_scene_conflict = !open_scene.empty() && conflict.path == open_scene;
    const bool unsaved_open_scene = open_scene_conflict && session.unsaved();
    const bool touches_clean_open_scene =
        open_scene_conflict && !unsaved_open_scene && disk_changes;

    std::optional<Session::SavedWorld> reloaded_world;
    std::optional<json::Value> current_scene_doc;
    std::optional<json::Value> disk_after_doc;
    const bool patch_unsaved_world = unsaved_open_scene &&
                                     (conflict.kind == "field" || conflict.kind == "json") &&
                                     choice.mode != history::ResolveChoice::Mode::Mine;
    if (unsaved_open_scene && (conflict.kind == "field" || conflict.kind == "json")) {
        current_scene_doc = world::save_scene(session.world());
        if (patch_unsaved_world) {
            auto patched = history::apply_resolution_to_json(*current_scene_doc, conflict, choice,
                                                             recorder->store());
            if (!patched) {
                if (patched.error().code == ErrorCode::InvalidArgument) {
                    return param_error(code::kInvalidArgument, choice.error_path,
                                       patched.error().message);
                }
                return Reply::failure(patched.error());
            }
            world::World scratch(session.components());
            scratch.set_file_reader(project_reader(session));
            auto loaded_scene = world::load_scene(scratch, patched.value());
            if (!loaded_scene) {
                return Reply::failure(code::kConflict, "the resolved scene would not load: " +
                                                           loaded_scene.error().message);
            }
            reloaded_world =
                Session::SavedWorld{world::save_scene(scratch), scratch.prefab_links()};
        }
        if (!plan.remove_file) {
            if (auto parsed_disk = json::parse(plan.content_bytes)) {
                world::World disk_scratch(session.components());
                disk_scratch.set_file_reader(project_reader(session));
                if (world::load_scene(disk_scratch, parsed_disk.value()).ok()) {
                    disk_after_doc = world::save_scene(disk_scratch);
                } else {
                    disk_after_doc = std::move(parsed_disk).value();
                }
            }
        }
    } else if (touches_clean_open_scene && !plan.remove_file) {
        auto parsed = json::parse(plan.content_bytes);
        if (!parsed) {
            return Reply::failure(code::kConflict, "the resolved scene is not valid JSON: " +
                                                       parsed.error().message);
        }
        world::World scratch(session.components());
        scratch.set_file_reader(project_reader(session));
        auto loaded_scene = world::load_scene(scratch, parsed.value());
        if (!loaded_scene) {
            return Reply::failure(code::kConflict, "the resolved scene would not load: " +
                                                       loaded_scene.error().message);
        }
        reloaded_world = Session::SavedWorld{world::save_scene(scratch), scratch.prefab_links()};
    }

    if (disk_changes) {
        if (plan.remove_file) {
            if (auto removed = session.stage_remove(plan.path); !removed) {
                return Reply::failure(removed.error());
            }
        } else {
            if (auto staged = session.stage_file(plan.path, plan.content_bytes); !staged) {
                return Reply::failure(staged.error());
            }
        }
        session.add_undo_file(plan.path, plan.before_bytes, after_bytes);
    }
    if (unsaved_open_scene) {
        const json::Value* resulting_doc = nullptr;
        if (reloaded_world.has_value()) {
            if (!current_scene_doc.has_value() || reloaded_world->scene != *current_scene_doc) {
                session.restore(*reloaded_world);
            }
            resulting_doc = &reloaded_world->scene;
        } else if (current_scene_doc.has_value()) {
            resulting_doc = &*current_scene_doc;
        }
        if (resulting_doc != nullptr && disk_after_doc.has_value() &&
            *resulting_doc == *disk_after_doc) {
            session.set_saved_world(*resulting_doc);
        }
    } else if (touches_clean_open_scene) {
        if (reloaded_world.has_value()) {
            session.restore(*reloaded_world);
            session.set_scene_path(open_scene);
        } else if (plan.remove_file) {
            session.set_saved_world(json::Value());
        }
    }

    const std::string writer_key = recorder->writer().key();
    const history::Settings settings = recorder->options().settings;
    Session::HistoryResolution resolution;
    resolution.resolves = plan.resolves_ids;
    resolution.seen_override = plan.seen_override;
    resolution.force_files.push_back({plan.path, plan.before_bytes, after_bytes});
    resolution.on_recorded =
        [project_root, settings, conflict, writer_key, deleted = plan.remove_file,
         after_hash = plan.after_hash, before_bytes = plan.before_bytes,
         after_bytes](const std::string& id, std::int64_t n, const std::string& time,
                      const std::map<std::string, std::int64_t>& view) -> Result<void> {
        history::LastSet last;
        last.id = id;
        last.writer = writer_key;
        last.n = n;
        last.time = time;
        last.view = view;
        last.deleted = deleted;
        last.object = after_hash.value_or(std::string{});
        return history::finish_resolution(project_root, settings, conflict, last, before_bytes,
                                          after_bytes);
    };
    session.set_history_resolution(std::move(resolution));

    const std::int64_t remaining =
        state.conflicts.empty() ? 0 : static_cast<std::int64_t>(state.conflicts.size() - 1);
    json::Object result;
    result["conflict"] = conflict.id;
    result["path"] = conflict.path;
    result["kind"] = conflict.kind;
    result["choice"] = std::move(choice_label);
    result["entry"] = json::Value();
    result["remaining_conflicts"] = remaining;
    return Reply::success(json::Value(std::move(result)));
}

Reply history_sync(Session& session, const json::Value& /*params*/) {
    Reply failure;
    history::Recorder* recorder = require_recorder(session, failure);
    if (recorder == nullptr) {
        return failure;
    }
    const history::Settings& settings = recorder->options().settings;
    if (settings.mode != history::Settings::Mode::Shared) {
        return Reply::failure(
            code::kInvalidArgument,
            R"(history.mode must be "shared" to sync with a remote history server)");
    }
    if (settings.server.empty()) {
        return Reply::failure(code::kInvalidArgument, "history.server is not set in project.json");
    }
    const int timeout = recorder->options().remote_options.timeout_seconds > 0
                            ? recorder->options().remote_options.timeout_seconds
                            : 30;
    auto synced = recorder->sync_remote(true, true, true, timeout);
    if (!synced) {
        return Reply::failure(synced.error());
    }
    auto applied = session.apply_shared_history(true);
    if (!applied) {
        return Reply::failure(applied.error());
    }
    auto state =
        history::load_shared_state(history::shared_state_path(recorder->options().project_root));
    if (!state) {
        return Reply::failure(state.error());
    }
    json::Object out;
    out["pushed_lines"] = synced.value().pushed_lines;
    out["pushed_objects"] = synced.value().pushed_objects;
    out["pulled_lines"] = synced.value().pulled_lines;
    out["pulled_objects"] = synced.value().pulled_objects;
    out["applied_entries"] = applied.value();
    out["open_conflicts"] = static_cast<std::int64_t>(state.value().conflicts.size());
    out["remote"] = synced.value().remote;
    return Reply::success(json::Value(std::move(out)));
}

}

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
            "Project history: changes newest first, each with its ID, writer, machine, time, "
            "until, client, label, counts of entries and entities added, removed and changed, and "
            "up to 20 entities and files touched. Filter by client, entity, path or since; page "
            "with limit and before. snapshots: true lists snapshots instead (limit, since and "
            "before page them).",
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

    json::Value show_snapshot_param = string_param(
        "Instead of id: a snapshot's ID, prefix, start or exact label; gives its history.log item, "
        "its first 100 files and their count.");
    show_snapshot_param["minLength"] = 1;
    show_snapshot_param["maxLength"] = 200;
    json::Value show_frame_param;
    show_frame_param["type"] = "boolean";
    show_frame_param["default"] = false;
    show_frame_param["description"] =
        "With snapshot: also its picture as a base64 PNG, \"png\", with its size as frame.";
    registry.add({
        .name = "history.show",
        .description =
            "One change, with all its entries, or one entry: the change's summary as history.log "
            "gives it, and each entry's command, params, world changes and each file's unified "
            "line diff (3 lines of context; binary, too_large or missing when not diffable) with "
            "before/after sizes. Give id or snapshot, not both.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["id"] = id_param;
                schema["properties"]["snapshot"] = std::move(show_snapshot_param);
                schema["properties"]["frame"] = std::move(show_frame_param);
                schema["properties"]["values"] = std::move(values_param);
                schema["properties"]["full"] = std::move(full_param);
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
            "What the project's history store holds: mode, folder, machine, writers, changes, "
            "entries, snapshots, bytes, teammates_waiting, open_conflicts and the open change (id, "
            "label and entries) or null.",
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

    registry.add({
        .name = "history.conflicts",
        .description =
            "Open shared-history conflicts and superseded resolutions for the project. Empty in "
            "local mode or when no conflicts exist.",
        .capabilities = {Capability::Read},
        .effect = Effect::Read,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                schema["properties"]["path"] =
                    string_param("Only conflicts for this project file path.");
                return schema;
            }(),
        .handler = history_conflicts,
    });

    registry.add({
        .name = "history.resolve",
        .description =
            "Resolves an open shared-history conflict using mine, theirs, or an explicit value, "
            "recording a resolution entry that covers both conflicting sides.",
        .capabilities = {Capability::Edit, Capability::Filesystem},
        .effect = Effect::Edit,
        .params =
            [&] {
                json::Value schema = no_params_schema();
                json::Value conflict_param = string_param(
                    "The open conflict's ID, or any unique prefix of 4 or more hex digits.");
                conflict_param["minLength"] = 4;
                conflict_param["maxLength"] = 64;
                json::Value take_param;
                take_param["description"] =
                    R"("mine", "theirs", or an explicit JSON/string replacement value.)";
                json::Value value_param;
                value_param["description"] =
                    R"(An explicit literal value (mutually exclusive with take), so string values like "mine" or "theirs" are unambiguous.)";
                schema["properties"]["conflict"] = std::move(conflict_param);
                schema["properties"]["take"] = std::move(take_param);
                schema["properties"]["value"] = std::move(value_param);
                schema["required"] = json::Array{"conflict"};
                return schema;
            }(),
        .handler = history_resolve,
    });

    registry.add({
        .name = "history.sync",
        .description = "Pushes local shared-history entries and pulls teammates' entries from the "
                       "configured history.server, then applies pulled entries to disk and the "
                       "open scene.",
        .capabilities = {Capability::Read, Capability::Filesystem, Capability::Network},
        .effect = Effect::Read,
        .params = no_params_schema(),
        .handler = history_sync,
    });
}

namespace {

Result<std::string> short_snapshot(const history::Store& store, std::string_view id) {
    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return listed.error();
    }
    return snapshot_short_ids(listed.value()).of(id);
}

}

std::size_t label_length(std::string_view label) {
    std::size_t length = 0;
    for (std::size_t at = 0; at < label.size(); ++length) {
        (void)next_utf8(label, at);
    }
    return length;
}

std::string fit_snapshot_label(std::string_view label) {
    std::size_t at = 0;
    for (std::size_t kept = 0; kept < kMaxSnapshotLabel && at < label.size(); ++kept) {
        (void)next_utf8(label, at);
    }
    return std::string(label.substr(0, at));
}

Result<json::Value> snapshot_files(history::Recorder& recorder, std::string label) {
    if (label.empty()) {
        return make_error(ErrorCode::InvalidArgument, "a snapshot needs a label");
    }
    if (label_length(label) > kMaxSnapshotLabel) {
        return make_error(ErrorCode::InvalidArgument,
                          "a snapshot's label is at most 200 characters, as history.restore names "
                          "snapshots by labels that long");
    }
    history::SnapshotInput input;
    input.label = std::move(label);
    input.client = "slash-cli";
    const auto taken = recorder.snapshot(input);
    if (!taken) {
        return taken.error();
    }
    const auto short_id = short_snapshot(recorder.store(), taken.value().id);
    if (!short_id) {
        return short_id.error();
    }
    json::Array elsewhere;
    for (const history::OpenScene& open : history::open_scenes(recorder.options().project_root)) {
        if (!open.unsaved || open.session == recorder.writer().session) {
            continue;
        }
        json::Object item;
        item["session"] = open.session;
        item["client"] = open.client;
        item["scene"] = open.scene;
        elsewhere.emplace_back(std::move(item));
    }
    json::Object out;
    out["id"] = short_id.value();
    out["label"] = input.label;
    out["files"] = static_cast<std::int64_t>(taken.value().files);
    out["stored"] = static_cast<std::int64_t>(taken.value().stored);
    out["unsaved_elsewhere"] = std::move(elsewhere);
    return json::Value(std::move(out));
}

Reply restore_project(Session& session, std::string_view snapshot,
                      const std::vector<std::string>& paths, bool dry_run) {
    history::Recorder* recorder = session.options().history;
    if (recorder == nullptr) {
        return Reply::failure(code::kInvalidArgument, "project history is off");
    }
    const std::vector<work::RunningSession> running =
        work::running_sessions(recorder->options().project_root, recorder->writer().session);
    if (!running.empty()) {
        const work::RunningSession& first = running.front();
        const std::string& who = first.client.empty() ? first.host : first.client;
        std::string message = "session ";
        message += first.session;
        if (!who.empty()) {
            message += " (";
            message += who;
            message += ")";
        }
        message += " is running; restore once no agent is working in the project";
        json::Object data;
        data["session"] = first.session;
        data["client"] = first.client;
        data["host"] = first.host;
        return Reply::failure(code::kConflict, std::move(message), json::Value(std::move(data)));
    }
    const auto listed = history::list_snapshots(recorder->store());
    if (!listed) {
        return Reply::failure(listed.error());
    }
    const history::ShortIds ids = snapshot_short_ids(listed.value());
    const SnapshotResolution resolved = resolve_snapshot(listed.value(), ids, snapshot);
    if (resolved.ok && resolved.info.dropped) {
        return param_error(code::kInvalidArgument, "/snapshot",
                           "a dropped world can only be restored in a running session: open it "
                           "there with history.restore");
    }
    json::Object params;
    params["snapshot"] = std::string(snapshot);
    if (!paths.empty()) {
        params["paths"] = json::Array(paths.begin(), paths.end());
    }
    json::Object dry_params = params;
    dry_params["dry_run"] = true;
    Reply planned = session.call("history.restore", json::Value(std::move(dry_params)));
    if (!planned.ok) {
        return planned;
    }
    if (dry_run) {
        return planned;
    }
    const json::Value* plan = planned.value.find("result");
    std::string label = plan != nullptr ? json::string_at(*plan, "label") : std::string();
    if (label.empty()) {
        label = std::string(snapshot);
    }
    history::SnapshotInput input;
    input.label = fit_snapshot_label("before restoring " + label);
    input.client = "slash-cli";
    const auto kept = recorder->snapshot(input);
    if (!kept) {
        return Reply::failure(kept.error());
    }
    const auto kept_id = short_snapshot(recorder->store(), kept.value().id);
    if (!kept_id) {
        Reply failed = Reply::failure(kept_id.error());
        failed.message += "; the project as it was is kept as snapshot ";
        failed.message += kept.value().id;
        failed.data["kept"] = kept.value().id;
        return failed;
    }
    Reply restored = session.call("history.restore", json::Value(std::move(params)));
    if (!restored.ok) {
        restored.message += "; the project as it was is kept as snapshot ";
        restored.message += kept_id.value();
        restored.data["kept"] = kept_id.value();
        return restored;
    }
    restored.value["kept"] = kept_id.value();
    return restored;
}

namespace {

json::Object shared_conflict_json(const history::SharedConflict& conflict) {
    json::Object item;
    item["id"] = conflict.id;
    item["kind"] = conflict.kind;
    item["path"] = conflict.path;
    item["scene"] = conflict.scene;
    item["entity"] = conflict.entity;
    item["component"] = conflict.component;
    item["pointer"] = conflict.pointer;
    item["at"] = conflict.at;
    item["base"] = cut_inline(conflict.base);
    item["mine"] = cut_inline(conflict.mine);
    item["theirs"] = cut_inline(conflict.theirs);
    item["mine_entry"] = conflict.mine_entry;
    item["theirs_entry"] = conflict.theirs_entry;
    item["mine_client"] = conflict.mine_client;
    item["theirs_client"] = conflict.theirs_client;
    item["mine_machine"] = conflict.mine_machine;
    item["theirs_machine"] = conflict.theirs_machine;
    return item;
}

struct OpenedHistoryStore {
    std::string root;
    history::Settings settings;
    std::unique_ptr<history::Store> store;
};

Reply open_project_history_store(const std::string& project_root, OpenedHistoryStore& out) {
    out.root = project_root.empty() ? std::string(".") : project_root;
    std::string project_file = out.root;
    if (!project_file.empty() && project_file.back() != '/' && project_file.back() != '\\') {
        project_file += '/';
    }
    project_file += "project.json";
    if (!platform::exists(project_file)) {
        return Reply::failure(code::kInvalidArgument, "project history is off");
    }
    auto settings = history::read_settings(out.root);
    if (!settings) {
        return Reply::failure(settings.error());
    }
    if (settings.value().mode == history::Settings::Mode::Off) {
        return Reply::failure(code::kInvalidArgument, "project history is off");
    }
    out.settings = std::move(settings).value();
    if (out.settings.dir.empty()) {
        out.settings.dir =
            out.settings.mode == history::Settings::Mode::Shared ? "history" : ".slash/history";
    }
    std::string store_dir = out.root;
    if (!store_dir.empty() && store_dir.back() != '/' && store_dir.back() != '\\') {
        store_dir += '/';
    }
    store_dir += out.settings.dir;
    auto opened = history::Store::open(std::move(store_dir));
    if (!opened) {
        return Reply::failure(opened.error());
    }
    out.store = std::make_unique<history::Store>(std::move(opened).value());
    return Reply::success(json::Object{});
}

}

Reply resolve_project_file(const std::string& project_root, std::string_view rel_path,
                           bool dry_run) {
    OpenedHistoryStore opened;
    if (Reply failed = open_project_history_store(project_root, opened); !failed.ok) {
        return failed;
    }
    auto rebuilt = history::resolve_file_from_history(opened.root, *opened.store, opened.settings,
                                                      rel_path, dry_run);
    if (!rebuilt) {
        return Reply::failure(rebuilt.error());
    }
    const history::FileRebuildResult& r = rebuilt.value();
    if (!r.conflicts.empty()) {
        json::Array conflicts;
        conflicts.reserve(r.conflicts.size());
        for (const history::SharedConflict& conflict : r.conflicts) {
            conflicts.emplace_back(shared_conflict_json(conflict));
        }
        json::Object data;
        data["conflicts"] = std::move(conflicts);
        return Reply::failure(code::kConflict,
                              "unresolved conflicts remain for \"" + r.path +
                                  "\"; resolve them first",
                              json::Value(std::move(data)));
    }
    json::Object out;
    out["path"] = r.path;
    out["deleted"] = r.deleted;
    out["dry_run"] = r.dry_run;
    out["bytes"] = static_cast<std::int64_t>(r.bytes);
    out["hash"] = r.hash;
    return Reply::success(json::Value(std::move(out)));
}

Reply compact_project_history(const std::string& project_root, std::int64_t before_epoch_ms,
                              bool dry_run) {
    OpenedHistoryStore opened;
    if (Reply failed = open_project_history_store(project_root, opened); !failed.ok) {
        return failed;
    }
    const std::vector<work::RunningSession> running = work::running_sessions(opened.root);
    if (!running.empty()) {
        const work::RunningSession& first = running.front();
        const std::string& who = first.client.empty() ? first.host : first.client;
        std::string message = "session ";
        message += first.session;
        if (!who.empty()) {
            message += " (";
            message += who;
            message += ")";
        }
        message += " is running; compact once no agent is working in the project";
        json::Object data;
        data["session"] = first.session;
        data["client"] = first.client;
        data["host"] = first.host;
        return Reply::failure(code::kConflict, std::move(message), json::Value(std::move(data)));
    }
    auto compacted = history::compact_store(opened.root, *opened.store, opened.settings,
                                            before_epoch_ms, dry_run);
    if (!compacted) {
        return Reply::failure(compacted.error());
    }
    const history::CompactResult& r = compacted.value();
    json::Object out;
    out["removed_objects"] = r.removed_objects;
    out["freed_bytes"] = r.freed_bytes;
    out["kept_objects"] = r.kept_objects;
    out["dry_run"] = r.dry_run;
    return Reply::success(json::Value(std::move(out)));
}

}
