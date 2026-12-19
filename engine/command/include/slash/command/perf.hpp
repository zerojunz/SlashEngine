#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"

namespace slash::command {

void register_perf_commands(Registry& registry);

json::Value world_perf_stats(const Session& session, const json::Value& params);

}
