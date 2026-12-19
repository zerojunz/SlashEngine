#pragma once

#include "slash/command/session.hpp"
#include "slash/core/result.hpp"

#include <string>

namespace slash::command {

[[nodiscard]] Result<bool> stage_with_undo(Session& session, const std::string& file,
                                           std::string bytes);

}
