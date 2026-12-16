#pragma once

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"
#include "slash/core/result.hpp"

#include <string>
#include <string_view>
#include <vector>

// Project history commands: history.log, history.show, history.status and history.label.
namespace slash::history {
class Recorder;
}

namespace slash::command {

// Adds the four commands agents read and name the project's history with
// (session.options().history).
void register_history_commands(Registry& registry);

// What slash-cli history snapshot does: a snapshot of the project's files alone (no world, no
// frame) for client "slash-cli". Returns {"id": short, "label", "files", "stored",
// "unsaved_elsewhere": [{"session", "client", "scene"}]}, the last naming the other live
// sessions whose worlds hold edits that no file has, which the snapshot can't keep.
[[nodiscard]] Result<json::Value> snapshot_files(history::Recorder& recorder, std::string label);

// What slash-cli history restore does in a session of its own: refuses (a Conflict, -32005, naming
// the session and its client) while another session runs in the project, keeps the project as it
// is as a files-only snapshot labelled "before restoring <label>", then runs history.restore.
// With `dry_run` it keeps nothing and changes nothing. The reply is history.restore's plus "kept":
// the short ID of the snapshot kept. Fails when the session has no project history.
[[nodiscard]] Result<json::Value> restore_project(Session& session, std::string_view snapshot,
                                                  std::vector<std::string> paths, bool dry_run);

} // namespace slash::command
