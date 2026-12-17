#include "checkpoints.hpp"

#include "history_diff.hpp"
#include "thumbnail.hpp"

#include "slash/command/history.hpp"
#include "slash/command/session.hpp"
#include "slash/command/work.hpp"
#include "slash/core/sha256.hpp"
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
#include <tuple>
#include <utility>
#include <vector>

// Checkpoints are project history snapshots (engine/history): each one's manifest has a
// "checkpoint" block {"session", "n", "reason", "label", "line", "files", "removed", "entries"}, so
// a session's checkpoints are the snapshots that name it. "files" and "removed" are the paths the
// session wrote through history writers on any machine since its last checkpoint, and "entries"
// is, per machine, the number of that machine's last log line then, where the next checkpoint's
// files begin. The folders earlier versions kept in .slash/work/checkpoints/ are neither read nor
// counted.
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
// made. It is never made here. `off` says project.json turns the history off.
struct Opened {
    std::unique_ptr<history::Store> store;
    bool off = false;
};

Result<Opened> open_store(std::string_view root) {
    Opened opened;
    const auto settings = history::read_settings(root);
    if (!settings) {
        return opened;
    }
    if (settings.value().mode == history::Settings::Mode::Off) {
        opened.off = true;
        return opened;
    }
    std::string dir = settings.value().dir;
    if (dir.empty()) {
        dir =
            settings.value().mode == history::Settings::Mode::Shared ? "history" : ".slash/history";
    }
    const std::string full = join(root, dir);
    if (!platform::exists(full)) {
        return opened;
    }
    auto store = history::Store::open(full);
    if (!store) {
        return store.error();
    }
    opened.store = std::make_unique<history::Store>(std::move(store).value());
    return opened;
}

// The checkpoints of `session` among a store's snapshots, oldest first, read from the manifests
// alone (checkpoints need no dropped worlds).
Result<std::vector<Checkpoint>> checkpoints_in(const history::Store& store,
                                               std::string_view session) {
    const auto listed = history::list_snapshots(store, false);
    if (!listed) {
        return listed.error();
    }
    std::vector<Checkpoint> list;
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
            list.push_back(std::move(*checkpoint));
        }
    }
    std::ranges::stable_sort(list, {}, [](const Checkpoint& checkpoint) { return checkpoint.n; });
    return list;
}

const Checkpoint* find_number(const std::vector<Checkpoint>& all, std::int64_t n) {
    const auto found =
        std::ranges::find_if(all, [&](const Checkpoint& entry) { return entry.n == n; });
    return found == all.end() ? nullptr : &*found;
}

// What the next checkpoint follows: the highest number kept and, per machine, the last log line
// any checkpoint covered.
struct Prior {
    std::int64_t n = 0;
    std::int64_t line = 0;
    EntryCounts entries;
};

Prior prior_of(const std::vector<Checkpoint>& all) {
    Prior prior;
    for (const Checkpoint& checkpoint : all) {
        prior.n = std::max(prior.n, checkpoint.n);
        if (checkpoint.n >= prior.n) {
            prior.line = checkpoint.line;
        }
        for (const auto& [machine, last] : checkpoint.entries) {
            std::int64_t& covered = prior.entries[machine];
            covered = std::max(covered, last);
        }
    }
    return prior;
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

// What a session's entries after those a checkpoint covered wrote, on every machine.
struct Written {
    // Paths whose last edit left a file, and paths whose last edit removed it.
    std::vector<std::string> files;
    std::vector<std::string> removed;
    // Each machine's last line number.
    EntryCounts entries;
    // The hash each path's last edit left it with; "" for a removal.
    std::map<std::string, std::string, std::less<>> last;
};

// One entry of a session's log, found while merging the machines' logs.
struct Edit {
    std::string time;
    std::int64_t n = 0;
    const json::Value* files = nullptr;
    // The last line of each other machine's log this entry's writer had seen when it wrote it.
    std::map<std::string, std::int64_t, std::less<>> seen;
};

// One machine's edits in log order, which is never reordered.
struct MachineEdits {
    std::string machine;
    std::vector<Edit> edits;
    std::size_t next = 0;
};

// Whether every line of another machine this edit had seen is merged already.
bool seen_merged(const Edit& edit, const std::vector<MachineEdits>& machines) {
    return std::ranges::all_of(edit.seen, [&](const auto& item) {
        const auto other = std::ranges::find(machines, item.first, &MachineEdits::machine);
        return other == machines.end() || other->next >= other->edits.size() ||
               other->edits[other->next].n > item.second;
    });
}

// The session's writes, read from the logs of every writer of its ID, on any machine, and merged:
// each machine's edits stay in log order, and the next one taken is the earliest by time among
// those whose writer had seen only lines already merged (`seen`, so an edit made after seeing
// another machine's comes after it whatever the clocks say), or, if none is ready, the earliest.
// Outside edits a session's recorder found are no work of the session's, so they are left out.
Result<Written> written_since(const history::Store& store, std::string_view session,
                              const EntryCounts& after) {
    const auto writers = store.writers();
    if (!writers) {
        return writers.error();
    }
    Written written;
    std::vector<std::vector<json::Value>> logs;
    std::vector<MachineEdits> machines;
    for (const history::Writer& writer : writers.value()) {
        if (writer.session != session) {
            continue;
        }
        auto lines = store.read_log(writer);
        if (!lines) {
            return lines.error();
        }
        logs.push_back(std::move(lines).value());
        const auto covered = after.find(writer.machine);
        const std::int64_t done = covered == after.end() ? 0 : covered->second;
        std::int64_t& last = written.entries[writer.machine];
        MachineEdits& mine = machines.emplace_back();
        mine.machine = writer.machine;
        // What this writer had seen of the session's other machines so far. A line carries only
        // the writers that moved since the line before (the first after a recorder opens carries
        // them all), on any line, so every line is folded in, even those that wrote no file.
        std::map<std::string, std::int64_t, std::less<>> known;
        for (const json::Value& line : logs.back()) {
            if (!line.is_object()) {
                continue;
            }
            const json::Value* n = line.find("n");
            if (n == nullptr || !n->is_int()) {
                continue;
            }
            last = std::max(last, n->as_int());
            // The writers' keys are "machine/session": only this session's other machines count.
            if (const json::Value* seen = line.find("seen"); seen != nullptr && seen->is_object()) {
                for (const auto& [key, seen_n] : seen->as_object()) {
                    const std::size_t slash = key.find('/');
                    if (slash != std::string::npos && key.substr(slash + 1) == session &&
                        seen_n.is_int()) {
                        std::int64_t& highest = known[key.substr(0, slash)];
                        highest = std::max(highest, seen_n.as_int());
                    }
                }
            }
            if (n->as_int() <= done || json::string_at(line, "id").empty() ||
                json::string_at(line, "command") == "outside") {
                continue;
            }
            const json::Value* files = line.find("files");
            if (files == nullptr || !files->is_object()) {
                continue;
            }
            mine.edits.push_back(Edit{json::string_at(line, "time"), n->as_int(), files, known});
        }
    }
    std::map<std::string, std::string, std::less<>> last_edit;
    for (;;) {
        MachineEdits* pick = nullptr;
        bool pick_ready = false;
        for (MachineEdits& mine : machines) {
            if (mine.next >= mine.edits.size()) {
                continue;
            }
            const Edit& head = mine.edits[mine.next];
            const bool ready = seen_merged(head, machines);
            const bool earlier =
                pick == nullptr || std::tie(head.time, mine.machine) <
                                       std::tie(pick->edits[pick->next].time, pick->machine);
            if (pick == nullptr || (ready && !pick_ready) || (ready == pick_ready && earlier)) {
                pick = &mine;
                pick_ready = ready;
            }
        }
        if (pick == nullptr) {
            break;
        }
        const Edit& edit = pick->edits[pick->next++];
        for (const auto& [path, pair] : edit.files->as_object()) {
            if (pair.is_array() && pair.as_array().size() == 2) {
                const json::Value& after_hash = pair.as_array()[1];
                last_edit[path] = after_hash.is_string() ? after_hash.as_string() : "";
            }
        }
    }
    for (const auto& [path, hash] : last_edit) {
        if (hash.empty()) {
            written.removed.push_back(path);
        } else {
            written.files.push_back(path);
        }
    }
    written.last = std::move(last_edit);
    return written;
}

// The last line of each other writer ("machine/session") a writer had seen at one of its lines.
using SeenLines = std::map<std::string, std::int64_t, std::less<>>;

// An entry of any session that touched a path: when, by whom, what it had seen and what it left.
struct Touch {
    std::string time;
    std::string writer;
    std::int64_t n = 0;
    std::shared_ptr<const SeenLines> seen;
    std::string hash;
    bool restored = false;
};

// Whether `a` was written after `b`: a writer's own lines by their order, then by what either had
// seen of the other's, and only when neither had seen the other by time, writer and line.
bool written_after(const Touch& a, const Touch& b) {
    if (a.writer == b.writer) {
        return a.n > b.n;
    }
    if (const auto seen = a.seen->find(b.writer); seen != a.seen->end() && seen->second >= b.n) {
        return true;
    }
    if (const auto seen = b.seen->find(a.writer); seen != b.seen->end() && seen->second >= a.n) {
        return false;
    }
    return std::tie(a.time, a.writer, a.n) > std::tie(b.time, b.writer, b.n);
}

// For each path whose latest entry of any session restored one of `snapshots`, the hash that
// restore left it with. A later edit by anyone, even one leaving the same bytes, takes the path
// out.
Result<std::map<std::string, std::string, std::less<>>>
left_by_restores(const history::Store& store, const std::set<std::string, std::less<>>& snapshots) {
    const auto writers = store.writers();
    if (!writers) {
        return writers.error();
    }
    std::map<std::string, Touch, std::less<>> latest;
    for (const history::Writer& writer : writers.value()) {
        const auto lines = store.read_log(writer);
        if (!lines) {
            return lines.error();
        }
        std::string name = writer.machine;
        name += '/';
        name += writer.session;
        // A line names only the writers that moved since the line before, so the view is carried.
        SeenLines known;
        for (const json::Value& line : lines.value()) {
            const json::Value* n = line.is_object() ? line.find("n") : nullptr;
            if (n == nullptr || !n->is_int()) {
                continue;
            }
            if (const json::Value* seen = line.find("seen"); seen != nullptr && seen->is_object()) {
                for (const auto& [key, seen_n] : seen->as_object()) {
                    if (seen_n.is_int()) {
                        std::int64_t& highest = known[key];
                        highest = std::max(highest, seen_n.as_int());
                    }
                }
            }
            const json::Value* files = line.find("files");
            if (files == nullptr || !files->is_object()) {
                continue;
            }
            const json::Value* restores = line.find("restores");
            const bool ours = restores != nullptr && restores->is_array() &&
                              std::ranges::any_of(restores->as_array(), [&](const json::Value& id) {
                                  return id.is_string() && snapshots.contains(id.as_string());
                              });
            Touch touch;
            touch.time = json::string_at(line, "time");
            touch.writer = name;
            touch.n = n->as_int();
            touch.seen = std::make_shared<const SeenLines>(known);
            touch.restored = ours;
            for (const auto& [path, pair] : files->as_object()) {
                if (!pair.is_array() || pair.as_array().size() != 2) {
                    continue;
                }
                const auto [at, added] = latest.try_emplace(path, touch);
                if (!added && !written_after(touch, at->second)) {
                    continue;
                }
                const json::Value& after_hash = pair.as_array()[1];
                at->second = touch;
                at->second.hash = after_hash.is_string() ? after_hash.as_string() : "";
            }
        }
    }
    std::map<std::string, std::string, std::less<>> left;
    for (const auto& [path, touch] : latest) {
        if (touch.restored) {
            left.emplace(path, touch.hash);
        }
    }
    return left;
}

json::Array strings(const std::vector<std::string>& list) {
    return {list.begin(), list.end()};
}

json::Value entries_json(const EntryCounts& entries) {
    json::Object object;
    for (const auto& [machine, last] : entries) {
        object[machine] = last;
    }
    json::Value value(std::move(object));
    return value;
}

Error history_off() {
    return make_error(ErrorCode::InvalidArgument, std::string(kHistoryOffMessage));
}

// Keeps the project as checkpoint `prior.n` + 1 of `journal_session`: a snapshot whose block
// names the files that session wrote, on any machine, since the entries `prior` covers. With
// `world`, the snapshot holds the session's world and a frame of it; without, the files alone.
Result<Checkpoint> keep_checkpoint(Session& session, history::Recorder& recorder,
                                   std::string_view journal_session, const Prior& prior,
                                   std::string_view reason, std::string_view label,
                                   std::int64_t line, bool world) {
    const std::int64_t n = prior.n + 1;
    auto written = written_since(recorder.store(), journal_session, prior.entries);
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
    checkpoint.entries = std::move(written.value().entries);

    json::Object block;
    block["session"] = std::string(journal_session);
    block["n"] = n;
    block["reason"] = std::string(reason);
    block["label"] = std::string(label);
    block["line"] = line;
    block["files"] = strings(checkpoint.files);
    block["removed"] = strings(checkpoint.removed);
    block["entries"] = entries_json(checkpoint.entries);

    history::SnapshotInput input;
    input.label = fit_snapshot_label("checkpoint " + std::to_string(n) + " of " +
                                     std::string(journal_session) + ": " +
                                     std::string(label.empty() ? reason : label));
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
Error error_of(const Reply& reply, std::string_view note = {}) {
    ErrorCode kind = ErrorCode::InvalidArgument;
    if (reply.code == code::kConflict) {
        kind = ErrorCode::Conflict;
    } else if (reply.code == code::kNotFound) {
        kind = ErrorCode::NotFound;
    } else if (reply.code == code::kPermissionDenied) {
        kind = ErrorCode::PermissionDenied;
    }
    std::string message = reply.message;
    message += note;
    return make_error(kind, std::move(message));
}

// A path's hash now: "" when there is no such file.
Result<std::string> hash_now(Session& session, const std::string& path) {
    auto text = session.read_project_file(path);
    if (!text) {
        return text.error();
    }
    const auto& content = text.value();
    if (!content.has_value()) {
        return std::string();
    }
    return sha256_hex(*content);
}

// The most paths a restore's reply lists.
constexpr std::size_t kShownPaths = 50;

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
    if (const json::Value* entries = value.find("entries");
        entries != nullptr && entries->is_object()) {
        for (const auto& [machine, last] : entries->as_object()) {
            if (last.is_int()) {
                checkpoint.entries[machine] = last.as_int();
            }
        }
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

Result<CheckpointSet> read_checkpoints(const Session& session, std::string_view journal_session) {
    history::Recorder* const recorder = session.options().history;
    if (recorder == nullptr) {
        return read_checkpoints(session.options().project_root, journal_session);
    }
    CheckpointSet set;
    set.store = &recorder->store();
    auto list = checkpoints_in(*set.store, journal_session);
    if (!list) {
        return list.error();
    }
    set.list = std::move(list).value();
    return set;
}

Result<CheckpointSet> read_checkpoints(std::string_view project_root,
                                       std::string_view journal_session) {
    auto opened = open_store(project_root);
    if (!opened) {
        return opened.error();
    }
    CheckpointSet set;
    set.off = opened.value().off;
    set.owned = std::move(opened.value().store);
    set.store = set.owned.get();
    if (set.store == nullptr) {
        return set;
    }
    auto list = checkpoints_in(*set.store, journal_session);
    if (!list) {
        return list.error();
    }
    set.list = std::move(list).value();
    return set;
}

std::vector<Checkpoint> list_checkpoints(std::string_view project_root, std::string_view session) {
    auto set = read_checkpoints(project_root, session);
    if (!set) {
        return {};
    }
    return std::move(set.value().list);
}

Result<std::string> checkpoint_frame(const CheckpointSet& kept, std::int64_t n) {
    const Checkpoint* found = find_number(kept.list, n);
    if (found == nullptr || kept.store == nullptr) {
        return make_error(ErrorCode::NotFound, "no checkpoint " + std::to_string(n));
    }
    if (!found->frame) {
        return make_error(ErrorCode::NotFound,
                          "checkpoint " + std::to_string(n) + " holds no frame");
    }
    history::SnapshotInfo info;
    info.id = found->snapshot;
    const auto manifest = history::load_snapshot(*kept.store, info);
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

Result<json::Value> compare_checkpoints(const CheckpointSet& kept, std::int64_t from,
                                        std::int64_t to,
                                        const world::ComponentRegistry& components) {
    const Checkpoint* from_found = find_number(kept.list, from);
    const Checkpoint* to_found = find_number(kept.list, to);
    for (const auto& [found, n] : {std::pair{from_found, from}, std::pair{to_found, to}}) {
        if (found == nullptr) {
            return make_error(ErrorCode::NotFound, "no checkpoint " + std::to_string(n));
        }
    }
    if (kept.store == nullptr || from_found == nullptr || to_found == nullptr) {
        return make_error(ErrorCode::NotFound, "no checkpoint " + std::to_string(from));
    }
    std::vector<SnapshotSide> sides;
    for (const Checkpoint* found : {from_found, to_found}) {
        history::SnapshotInfo info;
        info.id = found->snapshot;
        const auto manifest = history::load_snapshot(*kept.store, info);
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
        json::Value side = found->to_json();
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
        return history_off();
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
    const auto set = read_checkpoints(session, journal_session);
    if (!set) {
        return set.error();
    }
    const Checkpoint* found = find_number(set.value().list, n);
    if (found == nullptr) {
        return no_checkpoint(journal_session, n);
    }

    // The files the session wrote, on any machine, in any of its entries.
    const auto written = written_since(recorder->store(), journal_session, {});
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
    if (wanted.empty()) {
        return make_error(ErrorCode::NotFound, "session " + std::string(journal_session) +
                                                   " wrote no files in the project history");
    }
    if (wanted.size() > kMaxRestorePaths) {
        return make_error(ErrorCode::InvalidArgument,
                          "session " + std::string(journal_session) + " wrote " +
                              std::to_string(wanted.size()) +
                              " files, more than a restore takes at once");
    }

    // Paths someone else changed since the session last wrote them are put back as the session
    // had them; the reply says which. A path whose bytes already are the checkpoint's is not
    // written, and one a restore of the session's own checkpoints left, untouched since, is no
    // one's edit.
    history::SnapshotInfo found_info;
    found_info.id = found->snapshot;
    const auto manifest = history::load_snapshot(recorder->store(), found_info);
    if (!manifest) {
        return manifest.error();
    }
    const json::Value* manifest_files = manifest.value().find("files");
    std::set<std::string, std::less<>> own_snapshots;
    for (const Checkpoint& checkpoint : set.value().list) {
        own_snapshots.insert(checkpoint.snapshot);
    }
    const auto restored_here = left_by_restores(recorder->store(), own_snapshots);
    if (!restored_here) {
        return restored_here.error();
    }
    std::vector<std::string> overwritten;
    for (const std::string& path : wanted) {
        const auto last = written.value().last.find(path);
        if (last == written.value().last.end()) {
            continue;
        }
        const auto now = hash_now(session, path);
        if (!now) {
            return now.error();
        }
        const json::Value* version = manifest_files != nullptr && manifest_files->is_object()
                                         ? manifest_files->find(path)
                                         : nullptr;
        const std::string wanted_hash =
            version != nullptr && version->is_string() ? version->as_string() : std::string();
        const auto left = restored_here.value().find(path);
        const bool left_by_ours =
            left != restored_here.value().end() && left->second == now.value();
        if (now.value() != last->second && now.value() != wanted_hash && !left_by_ours) {
            overwritten.push_back(path);
        }
    }

    json::Object params;
    params["snapshot"] = found->snapshot;
    params["paths"] = json::Array(wanted.begin(), wanted.end());
    // Tried first, so a restore that can't happen keeps no checkpoint.
    json::Value trial = params;
    trial["dry_run"] = true;
    if (const Reply tried = session.call("history.restore", trial); !tried.ok) {
        return error_of(tried);
    }

    // The project as it is now, kept so the restore can be undone.
    const Prior prior = prior_of(set.value().list);
    auto kept_now =
        keep_checkpoint(session, *recorder, journal_session, prior, "restore",
                        "before restoring checkpoint " + std::to_string(n), prior.line, false);
    if (!kept_now) {
        return kept_now.error();
    }
    if (session.options().journal != nullptr &&
        session.options().journal->id() == journal_session) {
        session.options().journal->forget_last_checkpoint();
    }
    const Reply restored = session.call("history.restore", json::Value(std::move(params)));
    if (!restored.ok) {
        return error_of(restored, "; the project as it was is checkpoint " +
                                      std::to_string(kept_now.value().n));
    }
    json::Value result;
    result["restored"] = n;
    result["snapshot"] = short_snapshot_id(recorder->store(), found->snapshot);
    result["kept"] = kept_now.value().n;
    if (const json::Value* files = restored.value.find("files"); files != nullptr) {
        result["files"] = *files;
    }
    if (!overwritten.empty()) {
        json::Value changed;
        changed["count"] = static_cast<std::int64_t>(overwritten.size());
        json::Array shown;
        for (std::size_t i = 0; i < overwritten.size() && i < kShownPaths; ++i) {
            shown.emplace_back(overwritten[i]);
        }
        changed["paths"] = std::move(shown);
        result["overwritten"] = std::move(changed);
    }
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
    if (session.depth() > 1) {
        return make_error(ErrorCode::InvalidArgument, "work.checkpoint can't run inside a batch");
    }
    if (!journal->keeps_checkpoints()) {
        return make_error(ErrorCode::InvalidArgument,
                          "project.json's work block turns checkpoints off");
    }
    history::Recorder* recorder = session.options().history;
    if (recorder == nullptr) {
        return history_off();
    }
    journal->flush();
    // The journal remembers the last it kept, so only the first lists the store.
    Prior prior;
    if (const auto& last = journal->last_checkpoint(); last.has_value()) {
        prior.n = last->n;
        prior.entries = last->entries;
    } else {
        const auto set = read_checkpoints(session, journal->id());
        if (!set) {
            return set.error();
        }
        prior = prior_of(set.value().list);
    }
    auto taken = keep_checkpoint(session, *recorder, journal->id(), prior, reason, label,
                                 journal->line(), true);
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
