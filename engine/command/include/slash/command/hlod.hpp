#pragma once

#include "slash/command/command.hpp"

namespace slash::command {

// Adds hlod.build, which merges a group of models into one coarse stand-in (a hierarchical LOD,
// slash/scene3d/hlod.hpp) that VisibilityRange3D draws in their place further away.
void register_hlod_commands(Registry& registry);

} // namespace slash::command
