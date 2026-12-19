#pragma once


#include "slash/command/session.hpp"
#include "slash/core/result.hpp"

#include <string>
#include <string_view>

namespace slash::library {

[[nodiscard]] Result<std::string> asset_bytes(command::Session& session, std::string_view id);

void register_sprite_commands(command::Registry& registry);

}
