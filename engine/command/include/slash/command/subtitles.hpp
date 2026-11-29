#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds subtitles.check, which checks the project's subtitles files against common subtitling
// guides, and subtitles.get, which lists the lines playing now (slash/audio/subtitles.hpp).
void register_subtitle_commands(Registry& registry);

} // namespace slash::command
