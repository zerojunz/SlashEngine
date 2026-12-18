#pragma once

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"

#include <string>

namespace slash::command {

// Stages `bytes` as the project file `file` and records its undo (the file's old bytes, or its
// absence), unless the file already holds them. Returns true when it changed the file. Like every
// staged write, a failed command or a dry run puts the file back.
[[nodiscard]] Result<bool> stage_with_undo(Session& session, const std::string& file,
                                           std::string bytes);

} // namespace slash::command
