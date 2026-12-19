#pragma once

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"

namespace slash::command::detail {

[[nodiscard]] Reply library_preview(Session& session, const json::Value& params);
[[nodiscard]] Reply library_tune(Session& session, const json::Value& params);
void register_animation_edit(Registry& registry);

}
