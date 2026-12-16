#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace slash::history {
class Recorder;
}

namespace slash::command {

// Project history commands: history.log, history.show, history.status, history.label,
// history.diff, history.revert, history.snapshot and history.restore.
// Adds the commands agents read and name the project's history with
// (session.options().history).
void register_history_commands(Registry& registry);

// The longest snapshot label, in characters: history.snapshot's and history.restore's limit.
inline constexpr std::size_t kMaxSnapshotLabel = 200;
// The characters (code points) of a UTF-8 label, as the commands' schemas count them.
[[nodiscard]] std::size_t label_length(std::string_view label);
// A label the engine makes, such as "before restoring <label>", cut to kMaxSnapshotLabel
// characters (never inside one), so history.restore can name its snapshot by it.
[[nodiscard]] std::string fit_snapshot_label(std::string_view label);

// What slash-cli history snapshot does: a snapshot of the project's files alone (no world, no
// frame) for client "slash-cli". Returns {"id": short, "label", "files", "stored",
// "unsaved_elsewhere": [{"session", "client", "scene"}]}, the last naming the other live
// sessions whose worlds hold edits that no file has, which the snapshot can't keep. Refuses an
// empty label and one longer than kMaxSnapshotLabel characters.
[[nodiscard]] Result<json::Value> snapshot_files(history::Recorder& recorder, std::string label);

// What slash-cli history restore does in a session of its own: refuses (a Conflict, -32005,
// naming the session, its client and its host in data) while another session runs in the project,
// and refuses a dropped world (-32002 at /snapshot, before its paths are checked), which only a
// running session can keep open. Otherwise it keeps the project as it is as a files-only snapshot
// labelled "before restoring <label>" (cut to kMaxSnapshotLabel characters), then runs
// history.restore. A failure is the failing
// command's own reply (its code and data); one after the snapshot was kept names it in the message
// and in data.kept. With `dry_run` it keeps nothing and changes nothing, and the reply is the
// session's dry-run wrapper around history.restore's. The reply is history.restore's plus "kept":
// the short ID of the snapshot kept. Fails with -32002 when the session has no project history.
[[nodiscard]] Reply restore_project(Session& session, std::string_view snapshot,
                                    const std::vector<std::string>& paths, bool dry_run);

} // namespace slash::command
