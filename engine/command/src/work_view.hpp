#pragma once

#include "slash/command/command.hpp"
#include "slash/core/json.hpp"

#include <optional>
#include <string_view>

namespace slash::command::work {

[[nodiscard]] std::optional<Reply> forward_elsewhere(Session& session, std::string_view command,
                                                     const json::Value& params);

void register_view_commands(Registry& registry);

}
