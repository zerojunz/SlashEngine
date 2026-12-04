#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds aseprite.info, which says what an Aseprite file in the project holds: its size, frames
// and their durations, layers, tags and slices, and the texture and animation paths that name
// them (slash/canvas/aseprite.hpp).
void register_aseprite_commands(Registry& registry);

} // namespace slash::command
