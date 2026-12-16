#pragma once

#include <string_view>

// What the journals' upkeep in work.cpp needs of a session's checkpoints.
namespace slash::command::work {

// Removes the folder an earlier version kept a session's checkpoints in, if it is there.
void remove_checkpoints(std::string_view project_root, std::string_view session);

} // namespace slash::command::work
