#pragma once

#include "slash/command/command.hpp"
#include "slash/command/session.hpp"
#include "slash/core/json.hpp"

#include <optional>

namespace slash::soundtrack {

[[nodiscard]] std::optional<command::Reply> load_storyboard(command::Session& session,
                                                            json::Object& entries);

[[nodiscard]] command::Reply soundtrack_check(command::Session& session, const json::Value& params);

}
