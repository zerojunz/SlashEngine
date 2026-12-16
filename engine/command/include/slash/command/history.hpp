#pragma once

#include "slash/command/command.hpp"

// Project history commands: history.log, history.show, history.status and history.label.
namespace slash::command {

// Adds the four commands agents read and name the project's history with
// (session.options().history).
void register_history_commands(Registry& registry);

} // namespace slash::command
