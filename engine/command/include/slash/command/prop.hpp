#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds prop.generate, which makes a prop's model recipe and its material files from a kind of
// prop (slash/scene3d/prop.hpp), from parts an agent wrote or from a recipe it made before.
void register_prop_commands(Registry& registry);

} // namespace slash::command
