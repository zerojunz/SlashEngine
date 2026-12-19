#pragma once

#include "slash/ai/provider.hpp"
#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/result.hpp"

#include <span>
#include <string>
#include <vector>

namespace slash::ai {

[[nodiscard]] Result<std::vector<ToolSpec>> command_tools(const command::Registry& registry,
                                                          std::span<const std::string> names);

[[nodiscard]] std::vector<Message> run_tool_calls(command::Session& session,
                                                  const Message& message);

void register_commands(command::Registry& registry);

}
