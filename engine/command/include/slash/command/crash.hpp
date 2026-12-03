#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds crash.analyze, which reads the crash reports games write (slash/platform/crash.hpp) from
// the project's crash folder, <project>/.slash/crashes/, or another folder in the project where a
// player's reports were copied, groups them by cause and names the likely cause in the game's
// code.
void register_crash_commands(Registry& registry);

} // namespace slash::command
