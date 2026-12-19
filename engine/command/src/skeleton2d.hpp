#pragma once

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"

namespace slash::command::detail {

[[nodiscard]] Reply skeleton_get_2d(Session& session, entt::entity skeleton,
                                    const json::Value& params);
void register_skeleton2d_commands(Registry& registry);

}
