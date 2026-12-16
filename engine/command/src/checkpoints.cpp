#include "checkpoints.hpp"

#include "history_diff.hpp"
#include "thumbnail.hpp"

#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/history/log.hpp"
#include "slash/history/open_scenes.hpp"
#include "slash/history/recorder.hpp"
#include "slash/history/settings.hpp"
#include "slash/history/snapshot.hpp"
#include "slash/history/store.hpp"
#include "slash/platform/file.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Checkpoints are project history snapshots (engine/history): each one's manifest has a
// "checkpoint" block {"session", "n", "reason", "label", "line", "files", "removed", "entry"}, so a
// session's checkpoints are the snapshots that name it. "files" and "removed" are the paths the
// session's history writer wrote since its last checkpoint, and "entry" is the number of the
// writer's last log line then, where the next checkpoint's files begin. The folders earlier
// versions kept in .slash/work/checkpoints/ are neither read nor counted.
namespace slash::command::work {
namespace {

// The most paths history.restore takes.
constexpr std::size_t kMaxRestorePaths = 1000;

std::string join(std::string_view root, std::string_view relative) {
    std::string path(root);
    if (!path.empty() && path.back() != '/' && path.back() != '\\') {
        path += '/';
    }
    path += relative;
    return path;
}

std::string session_folder(std::string_view root, std::string_view session) {
    return join(join(root, kCheckpointsFolder), session);
}

// A path a checkpoint may hold: inside the project and outside .slash/.
bool keepable(std::string_view path) {
    if (path.empty() || path.front() == '/' || path.find(':') != std::string_view::npos ||
        path.find('\\') != std::string_view::npos || path.starts_with(".slash/")) {
        return false;
    }
    std::size_t at = 0;
    while (at <= path.size()) {
        const std::size_t end = std::min(path.find('/', at), path.size());
        const std::string_view part = path.substr(at, end - at);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        at = end + 1;
    }
    return true;
}

Error no_checkpoint(std::string_view session, std::int64_t n) {
    return make_error(ErrorCode::NotFound, "session " + std::string(session) +
                                               " has no checkpoint " + std::to_string(n));
}

// The project's history store when there is one to read: the history is on and its folder is
// made. It is never made here.
std::unique_ptr<history::Store> open_store(std::string_view root) {
    const auto settings = history::read_settings(root);
    if (!settings || settings.value().mode == history::Settings::Mode::Off) {
        return nullptr;
    }
    std::string dir = settings.value().dir;
    if (dir.empty()) {
        dir =
            settings.value().mode == history::Settings::Mode::Shared ? "history" : ".slash/history";
    }
    const std::string full = join(root, dir);
    if (!platform::exists(full)) {
        return nullptr;
    }
    auto opened = history::Store::open(full);
    if (!opened) {
        return nullptr;
    }
    return std::make_unique<history::Store>(std::move(opened).value());
}

// A checkpoint and the snapshot that holds it.
struct Found {
    Checkpoint checkpoint;
    history::SnapshotInfo info;
};

// A session's checkpoints, oldest first, with the store they are in (null when there is none).
struct Kept {
    std::unique_ptr<history::Store> store;
    std::vector<Found> found;
};

Kept read_kept(std::string_view root, std::string_view session) {
    Kept kept;
    kept.store = open_store(root);
    if (kept.store == nullptr) {
        return kept;
    }
    const auto listed = history::list_snapshots(*kept.store);
    if (!listed) {
        return kept;
    }
    for (const history::SnapshotInfo& info : listed.value()) {
        if (!info.checkpoint.is_object() ||
            json::string_at(info.checkpoint, "session") != session) {
            continue;
        }
        json::Value block = info.checkpoint;
        block["time"] = info.time;
        block["frame"] = info.frame;
        block["snapshot"] = info.id;
        if (std::optional<Checkpoint> checkpoint = Checkpoint::from_json(block);
            checkpoint.has_value()) {
            kept.found.push_back({std::move(*checkpoint), info});
        }
    }
    std::ranges::stable_sort(kept.found, {}, [](const Found& found) { return found.checkpoint.n; });
    return kept;
}

const Found* find_number(const std::vector<Found>& all, std::int64_t n) {
    const auto found =
        std::ranges::find_if(all, [&](const Found& entry) { return entry.checkpoint.n == n; });
    return found == all.end() ? nullptr : &*found;
}

// The number of the writer's last log line when the checkpoint was taken.
std::int64_t entry_of(const Found& found) {
    const json::Value* entry = found.info.checkpoint.find("entry");
    return entry != nullptr && entry->is_int() ? entry->as_int() : 0;
}

// The first eight or more digits of a snapshot's ID that no other snapshot's starts with.
std::string short_snapshot_id(const history::Store& store, const std::string& id) {
    const auto listed = history::list_snapshots(store);
    if (!listed) {
        return id.substr(0, 8);
    }
    std::vector<std::string> ids;
    ids.reserve(listed.value().size());
    for (const history::SnapshotInfo& info : listed.value()) {
        ids.push_back(info.id);
    }
    return history::ShortIds(std::move(ids)).of(id);
}

// What a writer's entries after the line numbered `after` wrote.
struct Written {
    // Paths whose last edit left a file, and paths whose last edit removed it.
    std::vector<std::string> files;
    std::vector<std::string> removed;
    // The number of the writer's last line.
    std::int64_t last = 0;
};

// Outside edits a session's recorder found are no work of the session's, so they are left out.
Result<Written> written_since(const history::Store& store, const history::Writer& writer,
                              std::int64_t after) {
    auto lines = store.read_log(writer);
    if (!lines) {
        return lines.error();
    }
    Written written;
    std::map<std::string, bool, std::less<>> gone;
    for (const json::Value& line : lines.value()) {
        if (!line.is_object()) {
            continue;
        }
        const json::Value* n = line.find("n");
        if (n == nullptr || !n->is_int()) {
            continue;
        }
        written.last = std::max(written.last, n->as_int());
        if (n->as_int() <= after || json::string_at(line, "id").empty() ||
            json::string_at(line, "command") == "outside") {
            continue;
        }
        const json::Value* files = line.find("files");
        if (files == nullptr || !files->is_object()) {
            continue;
        }
        for (const auto& [path, pair] : files->as_object()) {
            if (pair.is_array() && pair.as_array().size() == 2) {
                gone[path] = pair.as_array()[1].is_null();
            }
        }
    }
    for (const auto& [path, removed] : gone) {
        if (removed) {
            written.removed.push_back(path);
        } else {
            written.files.push_back(path);
        }
    }
    return written;
}

json::Array strings(const std::vector<std::string>& list) {
    return json::Array(list.begin(), list.end());
}

// Keeps the project as checkpoint n + 1 of `journal_session` (n the highest it has): a snapshot
// whose block names the files that session's history writer wrote since its last. With `world`,
// the snapshot holds the session's world and a frame of it; without, the files alone.
Result<Checkpoint> keep_checkpoint(Session& session, history::Recorder& recorder,
                                   std::string_view journal_session, std::string_view reason,
                                   std::string_view label, std::int64_t line, bool world) {
    const Kept kept = read_kept(session.options().project_root, journal_session);
    std::int64_t n = 1;
    std::int64_t after = 0;
    for (const Found& found : kept.found) {
        n = std::max(n, found.checkpoint.n + 1);
        after = std::max(after, entry_of(found));
    }
    const history::Writer writer{recorder.writer().machine, std::string(journal_session)};
    auto written = written_since(recorder.store(), writer, after);
    if (!written) {
        return written.error();
    }
    Checkpoint checkpoint;
    checkpoint.n = n;
    checkpoint.reason = reason;
    checkpoint.label = label;
    checkpoint.line = line;
    checkpoint.files = std::move(written.value().files);
    checkpoint.removed = std::move(written.value().removed);

    json::Object block;
    block["session"] = std::string(journal_session);
    block["n"] = n;
    block["reason"] = std::string(reason);
    block["label"] = std::string(label);
    block["line"] = line;
    block["files"] = strings(checkpoint.files);
    block["removed"] = strings(checkpoint.removed);
    block["entry"] = written.value().last;

    history::SnapshotInput input;
    input.label = label.empty() ? "checkpoint " + std::to_string(n) + ": " + std::string(reason)
                                : std::string(label);
    input.client = session.history_client();
    input.extra = json::Object{{"checkpoint", json::Value(std::move(block))}};
    if (world) {
        // A bare session's empty world would say nothing, so it is kept only when there is one.
        if (!session.scene_path().empty() || session.unsaved()) {
            input.world = history::SnapshotWorld{session.scene_path(), session.unsaved(),
                                                 session.save().scene};
        }
        input.frame = draw_thumbnail(session);
    }
    checkpoint.frame = input.frame.has_value();
    auto taken = recorder.snapshot(input);
    if (!taken) {
        return taken.error();
    }
    checkpoint.time = json::string_at(taken.value().manifest, "time");
    checkpoint.snapshot = taken.value().id;
    return checkpoint;
}

// A failed command's reply as an engine error.
Error error_of(const Reply& reply) {
    ErrorCode kind = ErrorCode::InvalidArgument;
    if (reply.code == code::kConflict) {
        kind = ErrorCode::Conflict;
    } else if (reply.code == code::kNotFound) {
        kind = ErrorCode::NotFound;
    } else if (reply.code == code::kPermissionDenied) {
        kind = ErrorCode::PermissionDenied;
    }
    return make_error(kind, reply.message);
}

} // namespace

json::Value Checkpoint::to_json() const {
    json::Value value;
    value["n"] = n;
    value["time"] = time;
    value["reason"] = reason;
    if (!label.empty()) {
        value["label"] = label;
    }
    value["line"] = line;
    json::Array written(files.begin(), files.end());
    value["files"] = std::move(written);
    if (!removed.empty()) {
        json::Array gone(removed.begin(), removed.end());
        value["removed"] = std::move(gone);
    }
    value["frame"] = frame;
    if (!snapshot.empty()) {
        value["snapshot"] = snapshot;
    }
    return value;
}

std::optional<Checkpoint> Checkpoint::from_json(const json::Value& value) {
    const json::Value* n = value.find("n");
    const json::Value* time = value.find("time");
    const json::Value* reason = value.find("reason");
    if (n == nullptr || !n->is_int() || time == nullptr || !time->is_string() ||
        reason == nullptr || !reason->is_string()) {
        return std::nullopt;
    }
    Checkpoint checkpoint;
    checkpoint.n = n->as_int();
    checkpoint.time = time->as_string();
    checkpoint.reason = reason->as_string();
    if (const json::Value* label = value.find("label"); label != nullptr && label->is_string()) {
        checkpoint.label = label->as_string();
    }
    if (const json::Value* line = value.find("line"); line != nullptr && line->is_int()) {
        checkpoint.line = line->as_int();
    }
    for (const auto& [key, list] :
         {std::pair{"files", &checkpoint.files}, std::pair{"removed", &checkpoint.removed}}) {
        if (const json::Value* paths = value.find(key); paths != nullptr && paths->is_array()) {
            for (const json::Value& path : paths->as_array()) {
                if (path.is_string() && keepable(path.as_string())) {
                    list->push_back(path.as_string());
                }
            }
        }
    }
    if (const json::Value* frame = value.find("frame"); frame != nullptr && frame->is_bool()) {
        checkpoint.frame = frame->as_bool();
    }
    if (const json::Value* snapshot = value.find("snapshot");
        snapshot != nullptr && snapshot->is_string()) {
        checkpoint.snapshot = snapshot->as_string();
    }
    return checkpoint;
}

std::vector<RunningSession> running_sessions(std::string_view project_root,
                                             std::string_view except_session) {
    std::map<std::string, RunningSession, std::less<>> by_id;
    for (const SessionEntry& entry : live_sessions(project_root)) {
        RunningSession& item = by_id[entry.id];
        item.session = entry.id;
        item.host = entry.host;
    }
    for (const history::OpenScene& open : history::open_scenes(project_root)) {
        RunningSession& item = by_id[open.session];
        item.session = open.session;
        item.client = open.client;
        item.scene = open.scene;
    }
    std::vector<RunningSession> running;
    for (auto& [id, item] : by_id) {
        if (id != except_session) {
            running.push_back(std::move(item));
        }
    }
    return running;
}

std::vector<Checkpoint> list_checkpoints(std::string_view project_root, std::string_view session) {
    std::vector<Checkpoint> list;
    for (Found& found : read_kept(project_root, session).found) {
        list.push_back(std::move(found.checkpoint));
    }
    return list;
}

Result<std::string> checkpoint_frame(std::string_view project_root, std::string_view session,
                                     std::int64_t n) {
    const Kept kept = read_kept(project_root, session);
    const Found* found = find_number(kept.found, n);
    if (found == nullptr || kept.store == nullptr) {
        return no_checkpoint(session, n);
    }
    if (!found->info.frame) {
        return make_error(ErrorCode::NotFound,
                          "checkpoint " + std::to_string(n) + " holds no frame");
    }
    const auto manifest = history::load_snapshot(*kept.store, found->info);
    if (!manifest) {
        return manifest.error();
    }
    const json::Value* frame = manifest.value().find("frame");
    if (frame == nullptr || !frame->is_object()) {
        return make_error(ErrorCode::NotFound,
                          "checkpoint " + std::to_string(n) + " holds no frame");
    }
    return kept.store->get(json::string_at(*frame, "object"));
}

Result<json::Value> compare_checkpoints(std::string_view project_root, std::string_view session,
                                        std::int64_t from, std::int64_t to,
                                        const world::ComponentRegistry& components) {
    const Kept kept = read_kept(project_root, session);
    const Found* from_found = find_number(kept.found, from);
    const Found* to_found = find_number(kept.found, to);
    for (const auto& [found, n] : {std::pair{from_found, from}, std::pair{to_found, to}}) {
        if (found == nullptr) {
            return no_checkpoint(session, n);
        }
    }
    if (kept.store == nullptr || from_found == nullptr || to_found == nullptr) {
        return no_checkpoint(session, from);
    }
    std::vector<SnapshotSide> sides;
    for (const Found* found : {from_found, to_found}) {
        const auto manifest = history::load_snapshot(*kept.store, found->info);
        if (!manifest) {
            return manifest.error();
        }
        auto side = snapshot_side(*kept.store, manifest.value());
        if (!side) {
            return side.error();
        }
        sides.push_back(std::move(side).value());
    }
    auto diff = diff_sides(sides[0], sides[1], components);
    if (!diff) {
        return diff.error();
    }
    json::Value result;
    for (const auto& [key, found] : {std::pair{"from", from_found}, std::pair{"to", to_found}}) {
        json::Value side = found->checkpoint.to_json();
        side.as_object().erase("files");
        side.as_object().erase("removed");
        side.as_object().erase("snapshot");
        result[key] = std::move(side);
    }
    if (const json::Value* files = diff.value().find("files"); files != nullptr) {
        result["files"] = *files;
    }
    if (const json::Value* world = diff.value().find("world"); world != nullptr) {
        if (const json::Value* entities = world->find("entities"); entities != nullptr) {
            result["entities"] = *entities;
        }
    }
    return result;
}

Result<json::Value> restore_checkpoint(Session& session, std::string_view journal_session,
                                       std::int64_t n) {
    history::Recorder* recorder = session.options().history;
    if (recorder == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "project history is off; there are no checkpoints");
    }
    const std::string& root = session.options().project_root;
    for (const RunningSession& running : running_sessions(root, recorder->writer().session)) {
        if (session.options().journal != nullptr &&
            running.session == session.options().journal->id()) {
            continue;
        }
        return make_error(ErrorCode::Conflict,
                          "session " + running.session + " (" +
                              (running.host.empty() ? running.client : running.host) +
                              ") is running; restore once no agent is working in the project");
    }
    const Kept kept = read_kept(root, journal_session);
    const Found* found = find_number(kept.found, n);
    if (found == nullptr) {
        return no_checkpoint(journal_session, n);
    }

    // The files the session's history writer wrote, in any of its entries.
    const history::Writer writer{recorder->writer().machine, std::string(journal_session)};
    auto written = written_since(recorder->store(), writer, 0);
    if (!written) {
        return written.error();
    }
    std::set<std::string, std::less<>> wanted;
    for (const std::vector<std::string>* list :
         {&written.value().files, &written.value().removed}) {
        for (const std::string& path : *list) {
            if (history::restore_path_problem(path).empty()) {
                wanted.insert(path);
            }
        }
    }
    if (wanted.size() > kMaxRestorePaths) {
        return make_error(ErrorCode::InvalidArgument,
                          "session " + std::string(journal_session) + " wrote " +
                              std::to_string(wanted.size()) +
                              " files, more than a restore takes at once");
    }

    // The project as it is now, kept first so the restore can be undone.
    const std::int64_t line = kept.found.empty() ? 0 : kept.found.back().checkpoint.line;
    auto kept_now =
        keep_checkpoint(session, *recorder, journal_session, "restore",
                        "before restoring checkpoint " + std::to_string(n), line, false);
    if (!kept_now) {
        return kept_now.error();
    }
    json::Array changed;
    if (!wanted.empty()) {
        json::Object params;
        params["snapshot"] = found->info.id;
        json::Array paths(wanted.begin(), wanted.end());
        params["paths"] = std::move(paths);
        const Reply restored = session.call("history.restore", json::Value(std::move(params)));
        if (!restored.ok) {
            return error_of(restored);
        }
        if (const json::Value* files = restored.value.find("files"); files != nullptr) {
            if (const json::Value* shown = files->find("paths");
                shown != nullptr && shown->is_array()) {
                changed = shown->as_array();
            }
        }
    }
    json::Value result;
    result["restored"] = n;
    result["snapshot"] = short_snapshot_id(recorder->store(), found->info.id);
    result["kept"] = kept_now.value().n;
    result["files"] = std::move(changed);
    return result;
}

Result<Checkpoint> take_checkpoint(Session& session, std::string_view reason,
                                   std::string_view label) {
    Journal* journal = session.options().journal;
    if (journal == nullptr) {
        return make_error(ErrorCode::InvalidArgument, "this session keeps no work journal");
    }
    if (session.watching()) {
        return make_error(ErrorCode::PermissionDenied, "watchers can't take checkpoints");
    }
    if (!journal->keeps_checkpoints()) {
        return make_error(ErrorCode::InvalidArgument,
                          "project.json's work block turns checkpoints off");
    }
    history::Recorder* recorder = session.options().history;
    if (recorder == nullptr) {
        return make_error(ErrorCode::InvalidArgument,
                          "project history is off; checkpoints are kept in it");
    }
    journal->flush();
    auto taken =
        keep_checkpoint(session, *recorder, journal->id(), reason, label, journal->line(), true);
    if (!taken) {
        return taken.error();
    }
    journal->note_checkpoint(taken.value());
    return taken;
}

void remove_checkpoints(std::string_view project_root, std::string_view session) {
    const std::string folder = session_folder(project_root, session);
    auto files = platform::list_files(folder);
    if (!files) {
        return;
    }
    std::set<std::string, std::greater<>> folders;
    for (const std::string& name : files.value()) {
        (void)platform::remove_file(join(folder, name));
        for (std::size_t slash = name.rfind('/'); slash != std::string::npos && slash > 0;
             slash = name.rfind('/', slash - 1)) {
            folders.insert(name.substr(0, slash));
        }
    }
    // Deepest first, so each is empty when removed.
    for (const std::string& name : folders) {
        (void)platform::remove_file(join(folder, name));
    }
    (void)platform::remove_file(folder);
}

} // namespace slash::command::work
