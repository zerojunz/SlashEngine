#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds code.list, code.read, code.write and code.edit: the game's C++ sources as text, read and
// changed through the session, so each change is an undo step, and the editor's code panel, a
// prompt's model and an agent change code the same way.
void register_code_commands(Registry& registry);

} // namespace slash::command
